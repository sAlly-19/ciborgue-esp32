from __future__ import annotations

import hashlib
import hmac
import os
import re
import shutil
import subprocess
import sys
import threading
import zipfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath
from typing import Any, Callable
from urllib.parse import urlparse

import requests
from PySide6.QtCore import QSettings

from app.config import APP_VERSION, PROJECT_ROOT
from app.logging_service import get_logger

UPDATE_REPO = "sAlly-19/ciborgue-esp32"
GITHUB_RELEASES_API = f"https://api.github.com/repos/{UPDATE_REPO}/releases?per_page=15"
GITHUB_RELEASES_PAGE = f"https://github.com/{UPDATE_REPO}/releases"
ALLOWED_UPDATE_HOSTS = frozenset(
    {
        "api.github.com",
        "github.com",
        "objects.githubusercontent.com",
        "release-assets.githubusercontent.com",
        "codeload.github.com",
    }
)
PROTECTED_RELATIVE_PATHS = frozenset(
    {
        ".env",
        "ciborgue_cameras.local.json",
        "ciborgue_memory_mirror.json",
        "logs",
        "diagnostics",
        "updates",
        ".venv",
        "venv",
        ".git",
    }
)
MAX_REDIRECTS = 5
DEFAULT_TIMEOUT_S = 15

_SEMVER_RE = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)$")
_WORKBENCH_TAG_RE = re.compile(r"^bancada-v?(\d+\.\d+\.\d+)$", re.IGNORECASE)
_SHA256_LINE_RE = re.compile(r"(?:sha-?256\s*[:=]\s*)?([a-fA-F0-9]{64})(?:\s+\*?([^\s]+))?", re.IGNORECASE)
_WINDOWS_ASSET_KEYWORDS = ("bancada", "workbench", "desktop", "windows", "win64", "win-x64", "ciborgue-pc")


class UpdateError(Exception):
    """Erro controlado durante verificacao, download ou aplicacao de atualizacao."""


class IntegrityError(UpdateError):
    """Erro de integridade ou seguranca (SHA-256 invalido, Zip-Slip ou host bloqueado)."""


@dataclass
class UpdateCheckResult:
    """Resultado consolidado da consulta de atualizacao para o App de Bancada."""

    status: str  # up_to_date | update_available | no_releases | error
    current_version: str
    latest_version: str = ""
    tag_name: str = ""
    channel: str = ""
    release_name: str = ""
    release_notes: str = ""
    published_at: str = ""
    release_url: str = GITHUB_RELEASES_PAGE
    update_mode: str = "manual_only"  # package_asset | git_source | source_zip | manual_only
    asset_name: str = ""
    asset_url: str = ""
    asset_size: int = 0
    expected_sha256: str = ""
    integrity_missing: bool = False
    compatibility_note: str = ""
    error_message: str = ""
    checked_at_utc: str = ""

    @property
    def has_update(self) -> bool:
        return self.status == "update_available"


def parse_semver(raw: str) -> tuple[int, int, int] | None:
    """Converte string SemVer estavel ('v2.4.0' ou '2.4.0') em tupla (major, minor, patch)."""
    if not raw or not isinstance(raw, str):
        return None
    m = _SEMVER_RE.match(raw.strip())
    if not m:
        return None
    return int(m.group(1)), int(m.group(2)), int(m.group(3))


def compare_semver(a: tuple[int, int, int] | str, b: tuple[int, int, int] | str) -> int:
    """Compara duas versoes SemVer retornando -1, 0 ou 1."""
    pa = parse_semver(a) if isinstance(a, str) else a
    pb = parse_semver(b) if isinstance(b, str) else b
    if pa is None or pb is None:
        raise ValueError("Versao SemVer invalida para comparacao.")
    if pa < pb:
        return -1
    if pa > pb:
        return 1
    return 0


def parse_release_tag(tag: str) -> tuple[tuple[int, int, int], str] | None:
    """Analisa tags oficiais ('bancada-vX.Y.Z' ou 'vX.Y.Z') retornando (semver, canal)."""
    clean = (tag or "").strip()
    if not clean:
        return None
    mw = _WORKBENCH_TAG_RE.match(clean)
    if mw:
        parsed = parse_semver(mw.group(1))
        return (parsed, "workbench") if parsed else None
    parsed = parse_semver(clean)
    if parsed:
        return parsed, "unified"
    return None


def validate_https_update_url(url: str) -> str:
    """Valida que a URL usa HTTPS sem credenciais embutidas e pertence a allowlist oficial."""
    clean = (url or "").strip()
    if not clean:
        raise IntegrityError("URL de atualizacao vazia.")
    parsed = urlparse(clean)
    if parsed.scheme.lower() != "https":
        raise IntegrityError(f"Esquema bloqueado para atualizacao: {parsed.scheme or 'vazio'}.")
    if parsed.username or parsed.password:
        raise IntegrityError("URL com credenciais embutidas nao e permitida.")
    host = (parsed.hostname or "").lower()
    if host not in ALLOWED_UPDATE_HOSTS:
        raise IntegrityError(f"Host nao autorizado para atualizacao: {host or 'desconhecido'}.")
    return clean


def extract_sha256_from_text(text: str, asset_name: str | None = None) -> str | None:
    """Extrai hash SHA-256 (64 hex) de checksums (.sha256/SHA256SUMS.txt) ou notas de release."""
    if not text:
        return None
    target_lower = Path(asset_name).name.lower() if asset_name else ""
    fallback_hash: str | None = None
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        m = _SHA256_LINE_RE.search(line)
        if not m:
            continue
        digest = m.group(1).lower()
        if target_lower:
            mentioned = (m.group(2) or "").strip()
            if mentioned and Path(mentioned).name.lower() == target_lower:
                return digest
            if target_lower in line.lower():
                return digest
            if "sha-256" in line.lower() or "sha256" in line.lower() or re.fullmatch(r"[a-fA-F0-9]{64}", line):
                if fallback_hash is None:
                    fallback_hash = digest
        else:
            return digest
    return fallback_hash


def compute_file_sha256(path: Path) -> str:
    """Calcula SHA-256 em streaming para evitar carga excessiva em memoria."""
    h = hashlib.sha256()
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest().lower()


def validate_zip_members(zip_path: Path) -> list[str]:
    """Inspeciona membros de um arquivo .zip bloqueando Zip-Slip e caminhos perigosos."""
    members: list[str] = []
    try:
        with zipfile.ZipFile(zip_path, "r") as zf:
            for info in zf.infolist():
                raw_name = info.filename
                if "\x00" in raw_name:
                    raise IntegrityError("Entrada ZIP invalida com byte nulo.")
                normalized = raw_name.replace("\\", "/")
                if normalized.startswith("/") or normalized.startswith("//"):
                    raise IntegrityError(f"Entrada ZIP absoluta bloqueada: {raw_name}")
                if len(normalized) >= 2 and normalized[1] == ":":
                    raise IntegrityError(f"Entrada ZIP com letra de drive bloqueada: {raw_name}")
                pure = PurePosixPath(normalized)
                if ".." in pure.parts:
                    raise IntegrityError(f"Tentativa de Zip-Slip detectada: {raw_name}")
                members.append(raw_name)
    except zipfile.BadZipFile as exc:
        raise IntegrityError(f"Arquivo ZIP corrompido ou invalido: {exc}") from exc
    return members


def _is_windows_workbench_asset(name: str) -> bool:
    low = (name or "").strip().lower()
    if not low or low.endswith((".apk", ".aab", ".sha256", ".txt", ".md")):
        return False
    if not low.endswith((".zip", ".exe")):
        return False
    return any(kw in low for kw in _WINDOWS_ASSET_KEYWORDS)


class WorkbenchUpdater:
    """Gerenciador hibrido de verificacao, download e aplicacao segura de atualizacoes."""

    def __init__(
        self,
        project_root: Path | None = None,
        current_version: str = APP_VERSION,
        session: Any = None,
        settings: QSettings | None = None,
        is_frozen: bool | None = None,
    ):
        self.project_root = Path(project_root) if project_root else PROJECT_ROOT
        self.current_version = current_version
        self.session = session or requests.Session()
        self.settings = settings or QSettings("CafeSistemas", "CiborgueBancada")
        self.is_frozen = bool(getattr(sys, "frozen", False)) if is_frozen is None else bool(is_frozen)
        self.logger = get_logger()
        self.updates_dir = self.project_root / "updates"

    def get_auto_check_enabled(self) -> bool:
        val = self.settings.value("updater/auto_check_on_startup", True)
        if isinstance(val, bool):
            return val
        return str(val).strip().lower() not in ("false", "0", "no", "off")

    def set_auto_check_enabled(self, enabled: bool):
        self.settings.setValue("updater/auto_check_on_startup", bool(enabled))

    def get_skipped_version(self) -> str:
        return str(self.settings.value("updater/skipped_version", "") or "").strip()

    def set_skipped_version(self, version: str):
        self.settings.setValue("updater/skipped_version", (version or "").strip())

    def get_last_check_utc(self) -> str:
        return str(self.settings.value("updater/last_check_utc", "") or "").strip()

    def _safe_get(
        self,
        url: str,
        headers: dict[str, str] | None = None,
        stream: bool = False,
        timeout: int = DEFAULT_TIMEOUT_S,
    ) -> Any:
        current = validate_https_update_url(url)
        req_headers = {
            "User-Agent": f"CiborgueBancada/{self.current_version} (Cafe-Sistemas)",
            **(headers or {}),
        }
        for _ in range(MAX_REDIRECTS + 1):
            resp = self.session.get(
                current,
                headers=req_headers,
                stream=stream,
                timeout=timeout,
                allow_redirects=False,
            )
            status_code = int(getattr(resp, "status_code", 0) or 0)
            if status_code in (301, 302, 303, 307, 308):
                loc = resp.headers.get("Location", "")
                if hasattr(resp, "close"):
                    resp.close()
                current = validate_https_update_url(loc)
                continue
            return resp
        raise IntegrityError("Limite de redirecionamentos excedido ao consultar atualizacao.")

    def _has_git_repo(self) -> bool:
        if self.is_frozen or not (self.project_root / ".git").exists():
            return False
        return shutil.which("git") is not None

    def _fetch_sha256_for_asset(self, assets: list[dict], asset_name: str, release_body: str) -> str | None:
        from_body = extract_sha256_from_text(release_body, asset_name=asset_name)
        if from_body:
            return from_body
        candidate_names = {
            f"{asset_name}.sha256".lower(),
            f"{asset_name}.sha256.txt".lower(),
            "sha256sums.txt",
            "checksums.txt",
        }
        for asset in assets:
            if not isinstance(asset, dict):
                continue
            name = str(asset.get("name", "") or "").strip()
            if name.lower() not in candidate_names:
                continue
            dl_url = str(asset.get("browser_download_url", "") or "").strip()
            if not dl_url:
                continue
            try:
                resp = self._safe_get(dl_url, timeout=10)
                if getattr(resp, "status_code", 0) == 200:
                    digest = extract_sha256_from_text(getattr(resp, "text", "") or "", asset_name=asset_name)
                    if digest:
                        return digest
            except Exception as exc:
                self.logger.warning("updater", "fetch_sha256", f"Falha ao ler arquivo de checksum {name}: {exc}")
        return None

    def check_for_updates(self) -> UpdateCheckResult:
        """Consulta GitHub Releases oficiais e retorna metadados + modo hibrido aplicavel."""
        checked_at = datetime.now(timezone.utc).isoformat(timespec="seconds")
        self.settings.setValue("updater/last_check_utc", checked_at)

        current_tuple = parse_semver(self.current_version)
        if current_tuple is None:
            return UpdateCheckResult(
                status="error",
                current_version=self.current_version,
                error_message=f"Versao local invalida: {self.current_version}",
                checked_at_utc=checked_at,
            )

        try:
            resp = self._safe_get(
                GITHUB_RELEASES_API,
                headers={"Accept": "application/vnd.github+json"},
            )
        except IntegrityError as exc:
            self.logger.error("updater", "check", f"Bloqueio de seguranca na consulta: {exc}", status="error")
            return UpdateCheckResult(
                status="error",
                current_version=self.current_version,
                error_message=str(exc),
                checked_at_utc=checked_at,
            )
        except Exception as exc:
            self.logger.warning("updater", "check", f"Falha de rede ao consultar releases: {exc}")
            return UpdateCheckResult(
                status="error",
                current_version=self.current_version,
                error_message="Nao foi possivel conectar ao GitHub para verificar atualizacoes.",
                checked_at_utc=checked_at,
            )

        code = int(getattr(resp, "status_code", 0) or 0)
        if code == 404:
            return UpdateCheckResult(
                status="no_releases",
                current_version=self.current_version,
                error_message="Nenhuma release publicada ainda no repositorio oficial.",
                checked_at_utc=checked_at,
            )
        if code == 403:
            return UpdateCheckResult(
                status="error",
                current_version=self.current_version,
                error_message="Limite temporario da API do GitHub atingido. Tente novamente em alguns minutos.",
                checked_at_utc=checked_at,
            )
        if code != 200:
            return UpdateCheckResult(
                status="error",
                current_version=self.current_version,
                error_message=f"Resposta inesperada do GitHub (HTTP {code}).",
                checked_at_utc=checked_at,
            )

        try:
            releases = resp.json()
        except Exception:
            return UpdateCheckResult(
                status="error",
                current_version=self.current_version,
                error_message="Resposta JSON invalida da API de releases.",
                checked_at_utc=checked_at,
            )

        if not isinstance(releases, list) or not releases:
            return UpdateCheckResult(
                status="no_releases",
                current_version=self.current_version,
                error_message="Nenhuma release publicada encontrada.",
                checked_at_utc=checked_at,
            )

        best_key: tuple[tuple[int, int, int], int] | None = None
        best_release: dict[str, Any] | None = None
        best_channel = ""
        best_ver_tuple: tuple[int, int, int] | None = None

        for rel in releases:
            if not isinstance(rel, dict):
                continue
            if rel.get("draft") or rel.get("prerelease"):
                continue
            tag = str(rel.get("tag_name", "") or "").strip()
            parsed = parse_release_tag(tag)
            if not parsed:
                continue
            ver_tuple, channel = parsed
            rank = (ver_tuple, 1 if channel == "workbench" else 0)
            if best_key is None or rank > best_key:
                best_key = rank
                best_release = rel
                best_channel = channel
                best_ver_tuple = ver_tuple

        if best_release is None or best_ver_tuple is None:
            return UpdateCheckResult(
                status="no_releases",
                current_version=self.current_version,
                error_message="Nenhuma release estavel compativel encontrada.",
                checked_at_utc=checked_at,
            )

        latest_str = f"{best_ver_tuple[0]}.{best_ver_tuple[1]}.{best_ver_tuple[2]}"
        tag_name = str(best_release.get("tag_name", "") or "").strip()
        release_name = str(best_release.get("name", "") or tag_name).strip()
        release_notes = str(best_release.get("body", "") or "").strip()
        published_at = str(best_release.get("published_at", "") or "").strip()
        raw_html_url = str(best_release.get("html_url", "") or GITHUB_RELEASES_PAGE).strip()
        try:
            release_url = validate_https_update_url(raw_html_url)
        except IntegrityError:
            release_url = GITHUB_RELEASES_PAGE

        if compare_semver(best_ver_tuple, current_tuple) <= 0:
            self.logger.info(
                "updater",
                "check",
                "App de Bancada ja esta atualizado",
                meta={"current": self.current_version, "latest": latest_str},
            )
            return UpdateCheckResult(
                status="up_to_date",
                current_version=self.current_version,
                latest_version=latest_str,
                tag_name=tag_name,
                channel=best_channel,
                release_name=release_name,
                release_notes=release_notes,
                published_at=published_at,
                release_url=release_url,
                checked_at_utc=checked_at,
            )

        assets = best_release.get("assets") if isinstance(best_release.get("assets"), list) else []
        preferred_ext = ".exe" if self.is_frozen else ".zip"
        win_asset = None
        for asset in assets:
            if not isinstance(asset, dict):
                continue
            aname = str(asset.get("name", "") or "").strip()
            if _is_windows_workbench_asset(aname):
                if win_asset is None or (
                    aname.lower().endswith(preferred_ext)
                    and not str(win_asset.get("name", "")).lower().endswith(preferred_ext)
                ):
                    win_asset = asset

        update_mode = "manual_only"
        asset_name = ""
        asset_url = ""
        asset_size = 0
        expected_sha256 = ""
        integrity_missing = False
        compat_note = "Preserva .env, cofre DPAPI e logs locais."

        if win_asset is not None:
            candidate_name = str(win_asset.get("name", "") or "").strip()
            candidate_url = str(win_asset.get("browser_download_url", "") or "").strip()
            try:
                validate_https_update_url(candidate_url)
                sha256 = self._fetch_sha256_for_asset(assets, candidate_name, release_notes)
                if sha256:
                    update_mode = "package_asset"
                    asset_name = candidate_name
                    asset_url = candidate_url
                    asset_size = int(win_asset.get("size", 0) or 0)
                    expected_sha256 = sha256
                    compat_note = "Pacote oficial Windows com verificacao SHA-256 obrigatoria."
                else:
                    integrity_missing = True
                    compat_note = (
                        f"Asset '{candidate_name}' encontrado sem checksum SHA-256 na release; "
                        "execucao automatica bloqueada por seguranca."
                    )
            except IntegrityError as exc:
                integrity_missing = True
                compat_note = str(exc)

        if update_mode == "manual_only" and not self.is_frozen:
            if self._has_git_repo():
                update_mode = "git_source"
                if integrity_missing:
                    compat_note += " Fallback seguro disponivel via Git (git pull --ff-only)."
                else:
                    compat_note = "Execucao Python via codigo-fonte: atualizacao controlada via Git (--ff-only)."
            else:
                zipball_url = str(best_release.get("zipball_url", "") or "").strip()
                if zipball_url:
                    try:
                        asset_url = validate_https_update_url(zipball_url)
                        asset_name = f"source-{tag_name}.zip"
                        update_mode = "source_zip"
                        compat_note = (
                            "Atualizacao via codigo-fonte oficial da tag no GitHub "
                            "(com backup automatico e preservacao do .env e cofre DPAPI)."
                        )
                    except IntegrityError:
                        update_mode = "manual_only"

        self.logger.info(
            "updater",
            "check",
            f"Nova versao detectada: {latest_str}",
            meta={"tag": tag_name, "mode": update_mode, "integrity_missing": integrity_missing},
        )
        return UpdateCheckResult(
            status="update_available",
            current_version=self.current_version,
            latest_version=latest_str,
            tag_name=tag_name,
            channel=best_channel,
            release_name=release_name,
            release_notes=release_notes,
            published_at=published_at,
            release_url=release_url,
            update_mode=update_mode,
            asset_name=asset_name,
            asset_url=asset_url,
            asset_size=asset_size,
            expected_sha256=expected_sha256,
            integrity_missing=integrity_missing,
            compatibility_note=compat_note,
            checked_at_utc=checked_at,
        )

    def download_and_verify_asset(
        self,
        result: UpdateCheckResult,
        on_progress: Callable[[int, str], None] | None = None,
        cancel_event: threading.Event | None = None,
    ) -> Path:
        """Baixa pacote em staging com redirecionamento restrito e valida SHA-256/Zip-Slip."""
        if not result.asset_url:
            raise UpdateError("Nenhum pacote valido disponivel para download.")
        if result.update_mode == "package_asset" and not result.expected_sha256:
            raise IntegrityError("Download bloqueado: pacote oficial sem SHA-256 declarado.")

        safe_tag = re.sub(r"[^A-Za-z0-9._-]", "_", result.tag_name or result.latest_version or "release")
        safe_name = Path(result.asset_name or f"update-{safe_tag}.zip").name
        staging_dir = self.updates_dir / "staging" / safe_tag
        staging_dir.mkdir(parents=True, exist_ok=True)
        part_path = staging_dir / f"{safe_name}.part"
        final_path = staging_dir / safe_name

        if part_path.exists():
            part_path.unlink()

        if on_progress:
            on_progress(5, f"Conectando ao GitHub para baixar {safe_name}...")

        resp = self._safe_get(result.asset_url, stream=True, timeout=30)
        code = int(getattr(resp, "status_code", 0) or 0)
        if code != 200:
            if hasattr(resp, "close"):
                resp.close()
            raise UpdateError(f"Falha ao baixar pacote (HTTP {code}).")

        total = int(resp.headers.get("Content-Length", result.asset_size or 0) or 0)
        downloaded = 0
        h = hashlib.sha256()

        try:
            with part_path.open("wb") as fh:
                for chunk in resp.iter_content(chunk_size=65536):
                    if cancel_event is not None and cancel_event.is_set():
                        raise UpdateError("Download cancelado pelo usuario.")
                    if not chunk:
                        continue
                    fh.write(chunk)
                    h.update(chunk)
                    downloaded += len(chunk)
                    if on_progress:
                        if total > 0:
                            pct = min(90, max(5, int((downloaded / total) * 85) + 5))
                        else:
                            pct = 50
                        on_progress(pct, f"Baixando {safe_name} ({downloaded // 1024} KB)...")
        except Exception:
            if part_path.exists():
                part_path.unlink(missing_ok=True)
            raise
        finally:
            if hasattr(resp, "close"):
                resp.close()

        actual_sha = h.hexdigest().lower()
        if result.expected_sha256:
            expected_sha = result.expected_sha256.strip().lower()
            if not hmac.compare_digest(actual_sha, expected_sha):
                part_path.unlink(missing_ok=True)
                self.logger.error(
                    "updater",
                    "verify_sha256",
                    "Checksum SHA-256 divergente; arquivo removido do staging",
                    status="error",
                    meta={"asset": safe_name},
                )
                raise IntegrityError(
                    "Falha de integridade SHA-256: o arquivo baixado nao corresponde ao hash oficial."
                )

        if final_path.exists():
            final_path.unlink()
        part_path.replace(final_path)

        if final_path.suffix.lower() == ".zip":
            if on_progress:
                on_progress(94, "Validando integridade dos arquivos do pacote ZIP...")
            validate_zip_members(final_path)

        self.logger.info(
            "updater",
            "download",
            "Pacote validado em staging",
            meta={"asset": safe_name, "bytes": downloaded, "sha256": actual_sha[:12]},
        )
        if on_progress:
            on_progress(100, f"Pacote {safe_name} validado com sucesso.")
        return final_path

    def prepare_zip_apply_script(self, staged_zip: Path, pid: int | None = None) -> Path:
        """Gera script PowerShell desacoplado que aplica ZIP em staging preservando segredos locais."""
        validate_zip_members(staged_zip)
        self.updates_dir.mkdir(parents=True, exist_ok=True)
        script_path = self.updates_dir / "apply_update.ps1"

        target_pid = int(pid if pid is not None else os.getpid())
        stamp = datetime.now(timezone.utc).strftime("%Y%m%d_%H%M%S")
        extract_dir = self.updates_dir / "staging" / f"extracted_{stamp}"
        backup_dir = self.updates_dir / f"backup_{stamp}"
        log_file = self.updates_dir / "apply.log"
        bat_path = self.project_root / "iniciar_ciborgue.bat"
        entry_py = self.project_root / "ciborgue.py"

        protected_ps = ", ".join(f"'{p}'" for p in sorted(PROTECTED_RELATIVE_PATHS))
        root_esc = str(self.project_root).replace("'", "''")
        zip_esc = str(staged_zip).replace("'", "''")
        ext_esc = str(extract_dir).replace("'", "''")
        bkp_esc = str(backup_dir).replace("'", "''")
        log_esc = str(log_file).replace("'", "''")
        bat_esc = str(bat_path).replace("'", "''")
        py_esc = str(entry_py).replace("'", "''")
        exe_esc = str(sys.executable).replace("'", "''")

        script_content = f"""$ErrorActionPreference = 'Stop'
$TargetPid = {target_pid}
$ZipPath = '{zip_esc}'
$ExtractDir = '{ext_esc}'
$BackupDir = '{bkp_esc}'
$ProjectRoot = '{root_esc}'
$LogFile = '{log_esc}'
$Protected = @({protected_ps})

function Write-UpdateLog([string]$Msg) {{
    $ts = (Get-Date).ToString('s')
    Add-Content -Path $LogFile -Value "[$ts] $Msg" -Encoding UTF8
}}

Write-UpdateLog "Aguardando encerramento do processo PID=$TargetPid"
for ($i = 0; $i -lt 40; $i++) {{
    $proc = Get-Process -Id $TargetPid -ErrorAction SilentlyContinue
    if (-not $proc) {{ break }}
    Start-Sleep -Milliseconds 500
}}

if (Test-Path $ExtractDir) {{ Remove-Item -Path $ExtractDir -Recurse -Force }}
New-Item -ItemType Directory -Path $ExtractDir -Force | Out-Null
Expand-Archive -Path $ZipPath -DestinationPath $ExtractDir -Force

$topItems = @(Get-ChildItem -Path $ExtractDir)
$SourceRoot = $ExtractDir
if ($topItems.Count -eq 1 -and $topItems[0].PSIsContainer) {{
    $SourceRoot = $topItems[0].FullName
}}

New-Item -ItemType Directory -Path $BackupDir -Force | Out-Null
Write-UpdateLog "Aplicando arquivos de $SourceRoot para $ProjectRoot"

Get-ChildItem -Path $SourceRoot -Force | ForEach-Object {{
    $name = $_.Name
    if ($Protected -contains $name) {{
        Write-UpdateLog "Item protegido preservado: $name"
        return
    }}
    $dest = Join-Path $ProjectRoot $name
    if (Test-Path $dest) {{
        $bkpTarget = Join-Path $BackupDir $name
        Copy-Item -Path $dest -Destination $bkpTarget -Recurse -Force -ErrorAction SilentlyContinue
    }}
    Copy-Item -Path $_.FullName -Destination $dest -Recurse -Force
}}

Write-UpdateLog "Atualizacao aplicada com sucesso; reiniciando App de Bancada"
if (Test-Path '{bat_esc}') {{
    Start-Process -FilePath 'cmd.exe' -ArgumentList '/c', '"{bat_esc}"' -WorkingDirectory $ProjectRoot
}} elseif (Test-Path '{py_esc}') {{
    Start-Process -FilePath '{exe_esc}' -ArgumentList '"{py_esc}"' -WorkingDirectory $ProjectRoot
}}
"""
        script_path.write_text(script_content, encoding="utf-8")
        return script_path

    def launch_detached_apply(self, script_path: Path):
        """Dispara o script de aplicacao em processo independente para substituir arquivos apos encerrar."""
        creation_flags = getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0) | getattr(subprocess, "DETACHED_PROCESS", 0)
        subprocess.Popen(
            ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script_path)],
            cwd=str(self.project_root),
            creationflags=creation_flags,
        )
        self.logger.info("updater", "launch_apply", "Script desacoplado de atualizacao iniciado", meta={"script": script_path.name})

    def launch_verified_installer(self, installer_path: Path):
        """Executa instalador Windows oficial previamente validado por SHA-256."""
        if not installer_path.exists():
            raise UpdateError("Instalador verificado nao encontrado em staging.")
        creation_flags = getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0) | getattr(subprocess, "DETACHED_PROCESS", 0)
        subprocess.Popen([str(installer_path)], cwd=str(installer_path.parent), creationflags=creation_flags)
        self.logger.info("updater", "launch_installer", "Instalador verificado iniciado", meta={"file": installer_path.name})

    def apply_git_source_update(
        self,
        on_progress: Callable[[int, str], None] | None = None,
        run_cmd: Callable[..., subprocess.CompletedProcess] | None = None,
    ) -> tuple[bool, str]:
        """Atualiza repositorio local via git pull --ff-only apenas se o working tree estiver limpo."""
        if not self._has_git_repo():
            return False, "Repositorio Git local indisponivel para atualizacao direta."
        runner = run_cmd or subprocess.run

        if on_progress:
            on_progress(15, "Verificando integridade do repositorio Git local...")

        status_proc = runner(
            ["git", "status", "--porcelain"],
            cwd=str(self.project_root),
            capture_output=True,
            text=True,
            timeout=15,
        )
        if status_proc.returncode != 0:
            return False, "Falha ao verificar status do repositorio Git local."
        if (status_proc.stdout or "").strip():
            self.logger.warning("updater", "git_pull", "Atualizacao Git recusada por alteracoes locais nao commitadas")
            return (
                False,
                "Existem alteracoes locais nao commitadas neste diretorio. "
                "Faca commit ou utilize a atualizacao manual pelo GitHub para nao perder alteracoes.",
            )

        remote_proc = runner(
            ["git", "remote", "get-url", "origin"],
            cwd=str(self.project_root),
            capture_output=True,
            text=True,
            timeout=10,
        )
        remote_url = (remote_proc.stdout or "").strip()
        if remote_proc.returncode != 0 or UPDATE_REPO.lower() not in remote_url.lower():
            return False, f"Remoto 'origin' inesperado ({remote_url or 'indefinido'}). Atualizacao abortada por seguranca."

        if on_progress:
            on_progress(50, "Sincronizando tags e baixando atualizacoes oficiais...")

        pull_proc = runner(
            ["git", "pull", "--ff-only", "origin"],
            cwd=str(self.project_root),
            capture_output=True,
            text=True,
            timeout=60,
        )
        if pull_proc.returncode != 0:
            err = (pull_proc.stderr or pull_proc.stdout or "").strip() or "Falha no git pull --ff-only."
            self.logger.error("updater", "git_pull", f"Falha ao atualizar via Git: {err}", status="error")
            return False, f"Nao foi possivel concluir o git pull --ff-only: {err}"

        if on_progress:
            on_progress(100, "Codigo-fonte atualizado com sucesso via Git.")
        self.logger.info("updater", "git_pull", "Codigo-fonte atualizado com git pull --ff-only")
        return True, "Codigo-fonte atualizado via Git preservando .env, cofre DPAPI e logs."
