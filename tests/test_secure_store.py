import base64
from pathlib import Path

from app.secure_store import SecureLocalStore


class _FakeXorProtector:
    def protect(self, plain: str) -> str:
        raw = bytes((b ^ 0x5A) for b in plain.encode("utf-8"))
        return "fake:" + base64.b64encode(raw).decode("ascii")

    def unprotect(self, cipher: str) -> str:
        if not cipher.startswith("fake:"):
            return cipher
        raw = base64.b64decode(cipher[5:].encode("ascii"))
        return bytes((b ^ 0x5A) for b in raw).decode("utf-8")


def test_secure_store_never_writes_plaintext_secrets(tmp_path: Path):
    store_file = tmp_path / "cameras.json"
    store = SecureLocalStore(path=store_file, protector=_FakeXorProtector())

    store.set_mesh_key("ChaveSuperSecretaLAN")
    store.save_cameras([
        {
            "id": "cam-portao",
            "name": "Portao",
            "ip": "192.168.1.55",
            "username": "admin",
            "password": "SenhaDaCamera987",
            "mode": "PC_BRIDGE_RTSP",
            "resolved_url": "rtsp://admin:SenhaDaCamera987@192.168.1.55:554/stream1",
            "sentinel": True,
        }
    ])
    tok = store.get_or_create_bridge_token()

    raw_disk = store_file.read_text(encoding="utf-8")
    assert "SenhaDaCamera987" not in raw_disk
    assert "ChaveSuperSecretaLAN" not in raw_disk
    assert tok not in raw_disk

    cams = store.get_cameras()
    assert len(cams) == 1
    assert cams[0]["password"] == "SenhaDaCamera987"
    assert cams[0]["resolved_url"] == "rtsp://admin:SenhaDaCamera987@192.168.1.55:554/stream1"
    assert store.get_mesh_key() == "ChaveSuperSecretaLAN"
    assert store.get_or_create_bridge_token() == tok
