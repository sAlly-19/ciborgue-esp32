import hashlib
import io
import os
import subprocess
import zipfile
from pathlib import Path

import pytest
from PySide6.QtCore import QSettings

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from app.updater import (
    IntegrityError,
    PROTECTED_RELATIVE_PATHS,
    UpdateCheckResult,
    WorkbenchUpdater,
    compare_semver,
    extract_sha256_from_text,
    parse_release_tag,
    parse_semver,
    validate_https_update_url,
    validate_zip_members,
)


class _FakeResponse:
    def __init__(self, status_code=200, json_data=None, text="", content=b"", headers=None):
        self.status_code = status_code
        self._json_data = json_data
        self.text = text
        self._content = content
        self.headers = headers or {}

    def json(self):
        return self._json_data

    def iter_content(self, chunk_size=65536):
        for i in range(0, len(self._content), chunk_size):
            yield self._content[i:i + chunk_size]

    def close(self):
        pass


class _FakeSession:
    def __init__(self, responder):
        self._responder = responder
        self.calls = []

    def get(self, url, **kwargs):
        self.calls.append((url, kwargs))
        return self._responder(url, kwargs)


def _memory_settings(tmp_path: Path) -> QSettings:
    return QSettings(str(tmp_path / "test_settings.ini"), QSettings.IniFormat)


def test_parse_release_tag_and_semver():
    assert parse_semver("v2.4.0") == (2, 4, 0)
    assert parse_semver("2.5.1") == (2, 5, 1)
    assert parse_semver("v2.5.0-beta.1") is None

    assert compare_semver("v2.4.0", "2.5.0") == -1
    assert compare_semver("2.5.0", "v2.5.0") == 0
    assert compare_semver("2.6.0", "2.5.9") == 1

    assert parse_release_tag("v2.5.0") == ((2, 5, 0), "unified")
    assert parse_release_tag("bancada-v2.5.0") == ((2, 5, 0), "workbench")
    assert parse_release_tag("bancada-2.5.1-rc1") is None


def test_https_allowlist_and_redirect_guard(tmp_path: Path):
    assert validate_https_update_url("https://api.github.com/repos/sAlly-19/ciborgue-esp32/releases")
    assert validate_https_update_url("https://objects.githubusercontent.com/artifact.zip")

    with pytest.raises(IntegrityError):
        validate_https_update_url("http://github.com/sAlly-19/ciborgue-esp32/releases")
    with pytest.raises(IntegrityError):
        validate_https_update_url("https://evil.example.com/payload.zip")
    with pytest.raises(IntegrityError):
        validate_https_update_url("https://user:pass@github.com/repo")

    def _redirect_evil(url, _kw):
        return _FakeResponse(status_code=302, headers={"Location": "https://evil.example.com/bad.zip"})

    updater = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.4.0",
        session=_FakeSession(_redirect_evil),
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )
    res = updater.check_for_updates()
    assert res.status == "error"
    assert "nao autorizado" in res.error_message.lower()


def test_check_for_updates_hybrid_modes(tmp_path: Path):
    sha_hex = "a" * 64
    releases_payload = [
        {"draft": True, "prerelease": False, "tag_name": "v9.9.9", "assets": []},
        {"draft": False, "prerelease": True, "tag_name": "v8.0.0", "assets": []},
        {
            "draft": False,
            "prerelease": False,
            "tag_name": "v2.5.0",
            "name": "Unified v2.5.0",
            "body": "Notas da unificada",
            "html_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/tag/v2.5.0",
            "assets": [
                {
                    "name": "ciborgue-app-v2.5.0.apk",
                    "browser_download_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/download/v2.5.0/ciborgue.apk",
                }
            ],
        },
        {
            "draft": False,
            "prerelease": False,
            "tag_name": "bancada-v2.5.0",
            "name": "Bancada v2.5.0",
            "body": f"Melhorias da bancada\nSHA-256: {sha_hex}",
            "html_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/tag/bancada-v2.5.0",
            "assets": [
                {
                    "name": "ciborgue-bancada-win64-v2.5.0.zip",
                    "size": 12345,
                    "browser_download_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/download/bancada-v2.5.0/ciborgue-bancada-win64-v2.5.0.zip",
                }
            ],
        },
    ]

    updater = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.4.0",
        session=_FakeSession(lambda _u, _kw: _FakeResponse(200, json_data=releases_payload)),
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )
    res = updater.check_for_updates()
    assert res.status == "update_available"
    assert res.tag_name == "bancada-v2.5.0"
    assert res.channel == "workbench"
    assert res.update_mode == "package_asset"
    assert res.expected_sha256 == sha_hex

    # Binario sem SHA-256 -> bloqueado e cai para source_zip (sem .git)
    no_sha_payload = [
        {
            "draft": False,
            "prerelease": False,
            "tag_name": "v2.6.0",
            "name": "Release sem SHA",
            "body": "Sem hash declarado",
            "html_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/tag/v2.6.0",
            "zipball_url": "https://codeload.github.com/sAlly-19/ciborgue-esp32/zip/refs/tags/v2.6.0",
            "assets": [
                {
                    "name": "ciborgue-bancada-setup.exe",
                    "browser_download_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/download/v2.6.0/ciborgue-bancada-setup.exe",
                }
            ],
        }
    ]
    updater_no_sha = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.4.0",
        session=_FakeSession(lambda _u, _kw: _FakeResponse(200, json_data=no_sha_payload)),
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )
    res_no_sha = updater_no_sha.check_for_updates()
    assert res_no_sha.status == "update_available"
    assert res_no_sha.integrity_missing is True
    assert res_no_sha.update_mode == "source_zip"

    # Mesma versao -> up_to_date
    updater_same = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.6.0",
        session=_FakeSession(lambda _u, _kw: _FakeResponse(200, json_data=no_sha_payload)),
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )
    assert updater_same.check_for_updates().status == "up_to_date"

    # 404 -> no_releases
    updater_404 = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.4.0",
        session=_FakeSession(lambda _u, _kw: _FakeResponse(404)),
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )
    assert updater_404.check_for_updates().status == "no_releases"


def test_extract_sha256_prefers_matching_asset():
    sums = f"{'1'*64}  outro-arquivo.zip\n{'b'*64} *ciborgue-bancada.zip\n"
    assert extract_sha256_from_text(sums, asset_name="ciborgue-bancada.zip") == "b" * 64


def test_download_and_verify_sha256_pass_and_mismatch(tmp_path: Path):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as zf:
        zf.writestr("app/config.py", "APP_VERSION = '2.5.0'\n")
    zip_bytes = buf.getvalue()
    valid_sha = hashlib.sha256(zip_bytes).hexdigest()

    res_ok = UpdateCheckResult(
        status="update_available",
        current_version="2.4.0",
        latest_version="2.5.0",
        tag_name="bancada-v2.5.0",
        update_mode="package_asset",
        asset_name="ciborgue-bancada.zip",
        asset_url="https://objects.githubusercontent.com/ciborgue-bancada.zip",
        asset_size=len(zip_bytes),
        expected_sha256=valid_sha,
    )
    updater = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.4.0",
        session=_FakeSession(lambda _u, _kw: _FakeResponse(200, content=zip_bytes, headers={"Content-Length": str(len(zip_bytes))})),
        settings=_memory_settings(tmp_path),
    )
    staged = updater.download_and_verify_asset(res_ok)
    assert staged.exists()
    assert staged.name == "ciborgue-bancada.zip"

    # Mismatch deve falhar e apagar arquivo parcial
    res_bad = UpdateCheckResult(
        status="update_available",
        current_version="2.4.0",
        latest_version="2.5.0",
        tag_name="bancada-v2.5.0-bad",
        update_mode="package_asset",
        asset_name="ciborgue-bancada.zip",
        asset_url="https://objects.githubusercontent.com/ciborgue-bancada.zip",
        asset_size=len(zip_bytes),
        expected_sha256="f" * 64,
    )
    with pytest.raises(IntegrityError):
        updater.download_and_verify_asset(res_bad)
    assert not (tmp_path / "updates" / "staging" / "bancada-v2.5.0-bad" / "ciborgue-bancada.zip.part").exists()


def test_validate_zip_members_blocks_zip_slip(tmp_path: Path):
    evil_zip = tmp_path / "evil.zip"
    with zipfile.ZipFile(evil_zip, "w") as zf:
        zf.writestr("../../outside.txt", "blocked")
    with pytest.raises(IntegrityError):
        validate_zip_members(evil_zip)


def test_git_source_update_refuses_dirty_tree(tmp_path: Path, monkeypatch):
    (tmp_path / ".git").mkdir()
    monkeypatch.setattr("app.updater.shutil.which", lambda cmd: "git" if cmd == "git" else None)

    updater = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.4.0",
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )

    calls = []

    def _dirty_runner(cmd, **_kw):
        calls.append(cmd)
        return subprocess.CompletedProcess(cmd, 0, stdout=" M app/config.py\n", stderr="")

    ok, msg = updater.apply_git_source_update(run_cmd=_dirty_runner)
    assert ok is False
    assert "alteracoes locais" in msg.lower()
    assert len(calls) == 1  # Recusou logo no git status --porcelain sem chamar pull


def test_prepare_zip_apply_script_preserves_protected_paths(tmp_path: Path):
    good_zip = tmp_path / "ciborgue-bancada.zip"
    with zipfile.ZipFile(good_zip, "w") as zf:
        zf.writestr("ciborgue.py", "print('ok')\n")

    updater = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="2.4.0",
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )
    script = updater.prepare_zip_apply_script(good_zip, pid=99999)
    assert script.exists()
    content = script.read_text(encoding="utf-8")
    for item in PROTECTED_RELATIVE_PATHS:
        assert f"'{item}'" in content
    assert "BackupDir" in content
    assert "&&" not in content
    assert "||" not in content


def test_frozen_prefers_exe_installer_while_source_prefers_zip(tmp_path: Path):
    sha_exe = "1" * 64
    sha_zip = "2" * 64
    releases_payload = [
        {
            "draft": False,
            "prerelease": False,
            "tag_name": "v2.5.0",
            "name": "Ciborgue v2.5.0",
            "body": f"{sha_exe}  CiborgueBancada-Setup-v2.5.0.exe\n{sha_zip}  ciborgue-bancada-win64-v2.5.0.zip\n",
            "html_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/tag/v2.5.0",
            "assets": [
                {
                    "name": "ciborgue-bancada-win64-v2.5.0.zip",
                    "size": 1000,
                    "browser_download_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/download/v2.5.0/ciborgue-bancada-win64-v2.5.0.zip",
                },
                {
                    "name": "CiborgueBancada-Setup-v2.5.0.exe",
                    "size": 2000,
                    "browser_download_url": "https://github.com/sAlly-19/ciborgue-esp32/releases/download/v2.5.0/CiborgueBancada-Setup-v2.5.0.exe",
                },
            ],
        }
    ]
    sess = _FakeSession(lambda _u, _kw: _FakeResponse(200, json_data=releases_payload))

    frozen_updater = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="1.0.0",
        session=sess,
        settings=_memory_settings(tmp_path),
        is_frozen=True,
    )
    res_frozen = frozen_updater.check_for_updates()
    assert res_frozen.update_mode == "package_asset"
    assert res_frozen.asset_name == "CiborgueBancada-Setup-v2.5.0.exe"
    assert res_frozen.expected_sha256 == sha_exe

    source_updater = WorkbenchUpdater(
        project_root=tmp_path,
        current_version="1.0.0",
        session=sess,
        settings=_memory_settings(tmp_path),
        is_frozen=False,
    )
    res_source = source_updater.check_for_updates()
    assert res_source.update_mode == "package_asset"
    assert res_source.asset_name == "ciborgue-bancada-win64-v2.5.0.zip"
    assert res_source.expected_sha256 == sha_zip
