from __future__ import annotations

import base64
import json
import os
import secrets
import threading
from pathlib import Path
from typing import Any, Protocol

from app.config import PROJECT_ROOT
from app.logging_service import get_logger

DEFAULT_STORE_PATH = PROJECT_ROOT / "ciborgue_cameras.local.json"


class SecretProtector(Protocol):
    def protect(self, plain: str) -> str: ...
    def unprotect(self, cipher: str) -> str: ...


class WindowsDpapiProtector:
    """Protecao criptografica vinculada ao usuario atual do Windows via DPAPI (win32crypt)."""

    def protect(self, plain: str) -> str:
        if not plain:
            return ""
        import win32crypt

        blob = win32crypt.CryptProtectData(plain.encode("utf-8"), "CiborgueLocalSecret", None, None, None, 0)
        return "dpapi:" + base64.b64encode(blob).decode("ascii")

    def unprotect(self, cipher: str) -> str:
        if not cipher:
            return ""
        if not cipher.startswith("dpapi:"):
            return cipher
        import win32crypt

        raw = base64.b64decode(cipher[6:].encode("ascii"))
        _, plain_bytes = win32crypt.CryptUnprotectData(raw, None, None, None, 0)
        return plain_bytes.decode("utf-8")


class SecureLocalStore:
    """Armazena configuracoes de cameras, mesh_key e token local protegidos via DPAPI."""

    def __init__(self, path: Path | None = None, protector: SecretProtector | None = None):
        self.path = Path(path) if path else DEFAULT_STORE_PATH
        self.protector: SecretProtector = protector or WindowsDpapiProtector()
        self.logger = get_logger()

    def _empty_state(self) -> dict[str, Any]:
        return {
            "version": 1,
            "mesh_key_enc": "",
            "bridge_token_enc": "",
            "device_token_enc": "",
            "cameras": [],
        }

    def load(self) -> dict[str, Any]:
        if not self.path.exists():
            return self._empty_state()
        try:
            data = json.loads(self.path.read_text(encoding="utf-8"))
            if not isinstance(data, dict):
                return self._empty_state()
            return data
        except Exception as exc:
            self.logger.error("secure_store", "load", f"Falha ao ler cofre local: {exc}", status="error")
            return self._empty_state()

    def save(self, data: dict[str, Any]):
        lock = getattr(self, "_lock", None)
        if lock is None:
            self._lock = threading.RLock()
            lock = self._lock
        with lock:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            tmp_path = self.path.with_suffix(self.path.suffix + ".tmp")
            tmp_path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
            os.replace(tmp_path, self.path)

    def _protect_safe(self, plain: str) -> str:
        if not plain:
            return ""
        return self.protector.protect(plain)

    def _unprotect_safe(self, cipher: str) -> str:
        if not cipher:
            return ""
        try:
            return self.protector.unprotect(cipher)
        except Exception as exc:
            self.logger.warning("secure_store", "unprotect", f"Nao foi possivel decifrar segredo local: {exc}")
            return ""

    def get_cameras(self) -> list[dict[str, Any]]:
        data = self.load()
        out: list[dict[str, Any]] = []
        for cam in data.get("cameras", []):
            if not isinstance(cam, dict):
                continue
            item = dict(cam)
            enc_pw = str(item.pop("password_enc", "") or "")
            enc_url = str(item.pop("resolved_url_enc", "") or "")
            item["password"] = self._unprotect_safe(enc_pw)
            if enc_url:
                item["resolved_url"] = self._unprotect_safe(enc_url)
            out.append(item)
        return out

    def save_cameras(self, cameras: list[dict[str, Any]]):
        data = self.load()
        stored: list[dict[str, Any]] = []
        for cam in cameras:
            if not isinstance(cam, dict):
                continue
            clean = {
                "id": str(cam.get("id", "")).strip(),
                "name": str(cam.get("name", "Camera")).strip() or "Camera",
                "ip": str(cam.get("ip", "")).strip(),
                "username": str(cam.get("username", "")).strip(),
                "mode": str(cam.get("mode", "ESP32_DIRECT_JPEG")).strip(),
                "port_http": int(cam.get("port_http", 80) or 80),
                "port_rtsp": int(cam.get("port_rtsp", 554) or 554),
                "rtsp_transport": str(cam.get("rtsp_transport", "tcp") or "tcp").strip().lower(),
                "sentinel": bool(cam.get("sentinel", False)),
                "patrol_included": bool(cam.get("patrol_included", True)),
                "custom_url": str(cam.get("custom_url", "")).strip(),
                "password_enc": self._protect_safe(str(cam.get("password", "") or "")),
                "resolved_url_enc": self._protect_safe(str(cam.get("resolved_url", "") or "")),
            }
            stored.append(clean)
        data["cameras"] = stored
        self.save(data)
        self.logger.info("secure_store", "save_cameras", "Lista de cameras salva com DPAPI", meta={"count": len(stored)})

    def get_mesh_key(self) -> str:
        return self._unprotect_safe(str(self.load().get("mesh_key_enc", "") or ""))

    def set_mesh_key(self, mesh_key: str):
        data = self.load()
        data["mesh_key_enc"] = self._protect_safe(mesh_key.strip())
        self.save(data)
        self.logger.info("secure_store", "set_mesh_key", "Chave de grupo LAN atualizada no cofre DPAPI")

    def get_or_create_bridge_token(self) -> str:
        data = self.load()
        existing = self._unprotect_safe(str(data.get("bridge_token_enc", "") or ""))
        if existing:
            return existing
        token = secrets.token_urlsafe(18)
        data["bridge_token_enc"] = self._protect_safe(token)
        self.save(data)
        return token

    def get_device_token(self) -> str:
        return self._unprotect_safe(str(self.load().get("device_token_enc", "") or ""))

    def get_lan_pairing(self) -> tuple[str, str]:
        encrypted = str(self.load().get("lan_pairing_enc", "") or "")
        try:
            pair = json.loads(self._unprotect_safe(encrypted))
            return str(pair["fingerprint"]), str(pair["token"])
        except (ValueError, TypeError, KeyError):
            return "", ""

    def set_lan_pairing(self, fingerprint: str, token: str):
        data = self.load()
        data["lan_pairing_enc"] = self._protect_safe(
            json.dumps({"fingerprint": fingerprint, "token": token})
        )
        data.pop("device_token_enc", None)
        self.save(data)

    def set_device_token(self, token: str):
        clean = (token or "").strip()
        if not clean:
            return
        if self.get_device_token() == clean:
            return
        data = self.load()
        data["device_token_enc"] = self._protect_safe(clean)
        self.save(data)
        self.logger.info("secure_store", "set_device_token", "DEVICE_TOKEN salvo no cofre DPAPI")
