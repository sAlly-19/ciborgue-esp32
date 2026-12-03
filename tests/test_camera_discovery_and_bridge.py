import io
from pathlib import Path
from unittest.mock import patch

import requests
from PIL import Image, ImageDraw

from app.camera_bridge import (
    CameraBridgeService,
    compute_frame_motion_score,
    resize_jpeg_for_tft,
)
from app.camera_discovery import parse_ws_discovery_xml, probe_camera_protocol
from app.secure_store import SecureLocalStore


class _MemProtector:
    def protect(self, plain: str) -> str:
        return "mem:" + plain

    def unprotect(self, cipher: str) -> str:
        return cipher[4:] if cipher.startswith("mem:") else cipher


def _make_test_jpeg(width: int = 640, height: int = 480, box_color=None) -> bytes:
    img = Image.new("RGB", (width, height), (24, 34, 48))
    if box_color:
        draw = ImageDraw.Draw(img)
        draw.rectangle([120, 90, 520, 390], fill=box_color)
    buf = io.BytesIO()
    img.save(buf, format="JPEG", quality=85)
    return buf.getvalue()


def test_parse_ws_discovery_xml_extracts_ip_and_name():
    xml = """<?xml version="1.0" encoding="UTF-8"?>
    <e:Envelope xmlns:e="http://www.w3.org/2003/05/soap-envelope"
                xmlns:d="http://schemas.xmlsoap.org/ws/2005/04/discovery">
      <e:Body>
        <d:ProbeMatches>
          <d:ProbeMatch>
            <d:Scopes>onvif://www.onvif.org/name/Intelbras_VIPC1230 onvif://www.onvif.org/location/portao</d:Scopes>
            <d:XAddrs>http://192.168.1.77:8080/onvif/device_service</d:XAddrs>
          </d:ProbeMatch>
        </d:ProbeMatches>
      </e:Body>
    </e:Envelope>"""
    parsed = parse_ws_discovery_xml(xml, "192.168.1.77")
    assert parsed is not None
    assert parsed["ip"] == "192.168.1.77"
    assert "Intelbras VIPC1230" in parsed["name"]


def test_resize_and_motion_score():
    f1 = _make_test_jpeg(640, 480)
    f2 = _make_test_jpeg(640, 480, box_color=(240, 240, 240))

    tft = resize_jpeg_for_tft(f1)
    assert tft[:3] == b"\xff\xd8\xff"
    with Image.open(io.BytesIO(tft)) as im:
        assert im.size == (296, 240)

    assert compute_frame_motion_score(f1, f1) == 0.0
    assert compute_frame_motion_score(f1, f2) > 20.0


def test_probe_camera_protocol_detects_direct_jpeg():
    sample_jpg = _make_test_jpeg(320, 240)

    class _Resp:
        def __init__(self, code, content):
            self.status_code = code
            self.content = content

    def _fake_get(url, auth=None, timeout=2.0, stream=False):
        if url.endswith("/snapshot.jpg"):
            return _Resp(200, sample_jpg)
        return _Resp(404, b"")

    with patch("app.camera_discovery.requests.get", side_effect=_fake_get):
        res = probe_camera_protocol("192.168.1.60", username="admin", password="123")
    assert res["ok"] is True
    assert res["mode"] == "ESP32_DIRECT_JPEG"
    assert res["resolved_url"] == "http://192.168.1.60/snapshot.jpg"


def test_camera_bridge_http_token_auth_and_snapshot(tmp_path: Path):
    store = SecureLocalStore(path=tmp_path / "store.json", protector=_MemProtector())
    bridge = CameraBridgeService(store=store, port=0)
    sample_jpg = _make_test_jpeg(400, 300)

    with patch("app.camera_bridge.requests.get") as mock_get:
        mock_get.return_value.status_code = 200
        mock_get.return_value.content = sample_jpg
        bridge.upsert_camera({
            "id": "cam-1",
            "name": "Garagem",
            "ip": "192.168.1.80",
            "mode": "ESP32_DIRECT_JPEG",
            "resolved_url": "http://192.168.1.80/snapshot.jpg",
        })

    bridge._start_http_server()
    try:
        r_health = requests.get(f"http://127.0.0.1:{bridge.port}/health", timeout=2)
        assert r_health.status_code == 200

        r_unauth = requests.get(f"http://127.0.0.1:{bridge.port}/snapshot/cam-1.jpg", timeout=2)
        assert r_unauth.status_code == 401

        with patch("app.camera_bridge.requests.get") as mock_get:
            mock_get.return_value.status_code = 200
            mock_get.return_value.content = sample_jpg
            r_ok = requests.get(
                f"http://127.0.0.1:{bridge.port}/snapshot/cam-1.jpg?token={bridge.token}",
                timeout=2,
            )
        assert r_ok.status_code == 200
        assert r_ok.content[:3] == b"\xff\xd8\xff"
    finally:
        bridge.stop()
