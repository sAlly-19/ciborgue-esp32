import io
from pathlib import Path
from unittest.mock import patch

import requests
from PIL import Image, ImageDraw

from app.camera_bridge import (
    CameraBridgeService,
    compute_frame_motion_score,
    extract_mjpeg_frames,
    resize_jpeg_for_tft,
)
from app.camera_discovery import (
    parse_ws_discovery_xml,
    probe_camera_protocol,
    render_test_pattern_jpeg,
)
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


def test_extract_mjpeg_frames_splits_and_preserves_trailing_partial():
    frame1 = _make_test_jpeg(64, 48, box_color=(200, 10, 10))
    frame2 = _make_test_jpeg(64, 48, box_color=(10, 200, 10))
    partial = b"\xff\xd8\xff\xe0\x00\x10JFIF"
    buf = bytearray(b"\x00\x01" + frame1 + b"\r\n--boundary\r\n" + frame2 + partial)

    frames = extract_mjpeg_frames(buf)
    assert len(frames) == 2
    assert frames[0] == frame1
    assert frames[1] == frame2
    assert bytes(buf) == partial


def test_render_test_pattern_jpeg_fits_tft_budget():
    jpg = render_test_pattern_jpeg("Teste Local 296x240")
    assert jpg[:3] == b"\xff\xd8\xff"
    assert jpg[-2:] == b"\xff\xd9"
    assert len(jpg) <= 32768
    with Image.open(io.BytesIO(jpg)) as img:
        assert img.size == (296, 240)


def test_probe_camera_protocol_reports_rtsp_405_user_cmd_set():
    with (
        patch("app.camera_discovery._try_http_jpeg", return_value=None),
        patch(
            "app.camera_discovery.inspect_rtsp_endpoint",
            return_value={
                "reachable": True,
                "status_code": 405,
                "has_user_cmd_set": True,
                "requires_auth": False,
                "raw_status": "RTSP/1.0 405 Method Not Allowed",
            },
        ),
        patch("app.camera_discovery.capture_rtsp_frame_ffmpeg", return_value=None) as mock_ff,
    ):
        res = probe_camera_protocol("192.0.2.170")

    mock_ff.assert_not_called()
    assert res["ok"] is False
    assert res["error_code"] == "RTSP_405"
    assert "Yoosee/Trolink" in res["summary"]


def test_probe_camera_protocol_reports_rtsp_401_without_credentials():
    with (
        patch("app.camera_discovery._try_http_jpeg", return_value=None),
        patch(
            "app.camera_discovery.inspect_rtsp_endpoint",
            return_value={
                "reachable": True,
                "status_code": 401,
                "has_user_cmd_set": False,
                "requires_auth": True,
                "raw_status": "RTSP/1.0 401 Unauthorized",
            },
        ),
        patch("app.camera_discovery.capture_rtsp_frame_ffmpeg", return_value=None) as mock_ff,
    ):
        res = probe_camera_protocol("192.0.2.171")

    mock_ff.assert_not_called()
    assert res["ok"] is False
    assert res["error_code"] == "RTSP_401"


def test_probe_camera_protocol_falls_back_to_udp_rtsp():
    sample_jpg = _make_test_jpeg(296, 240)
    calls: list[tuple[str, str]] = []

    def _fake_ffmpeg(url: str, timeout: float = 5.5, transport: str = "tcp") -> bytes | None:
        calls.append((url, transport))
        if transport == "udp" and url.endswith("/onvif1"):
            return sample_jpg
        return None

    with (
        patch("app.camera_discovery._try_http_jpeg", return_value=None),
        patch(
            "app.camera_discovery.inspect_rtsp_endpoint",
            return_value={
                "reachable": True,
                "status_code": 200,
                "has_user_cmd_set": False,
                "requires_auth": False,
                "raw_status": "RTSP/1.0 200 OK",
            },
        ),
        patch("app.camera_discovery.capture_rtsp_frame_ffmpeg", side_effect=_fake_ffmpeg),
    ):
        res = probe_camera_protocol("192.0.2.172")

    assert res["ok"] is True
    assert res["mode"] == "PC_BRIDGE_RTSP"
    assert res["rtsp_transport"] == "udp"
    assert res["resolved_url"] == "rtsp://192.0.2.172:554/onvif1"
    assert any(t == "udp" for _, t in calls)


def test_camera_bridge_503_no_probe_on_unresolved_and_200_on_test_pattern(tmp_path: Path):
    store = SecureLocalStore(path=tmp_path / "store.json", protector=_MemProtector())
    store.save_cameras([
        {
            "id": "cam-bad",
            "name": "Sem URL",
            "ip": "198.51.100.1",
            "mode": "PC_BRIDGE_RTSP",
            "resolved_url": "",
        },
        {
            "id": "local-test",
            "name": "Teste Local",
            "ip": "127.0.0.1",
            "custom_url": "test://pattern",
            "mode": "PC_BRIDGE_TEST",
            "resolved_url": "test://pattern",
        },
    ])
    bridge = CameraBridgeService(store=store, port=0)

    bridge._start_http_server()
    try:
        with patch("app.camera_bridge.probe_camera_protocol") as mock_probe:
            r_bad = requests.get(
                f"http://127.0.0.1:{bridge.port}/snapshot/cam-bad.jpg?token={bridge.token}",
                timeout=2,
            )
        mock_probe.assert_not_called()
        assert r_bad.status_code == 503
        assert r_bad.headers.get("X-Bridge-Error") == "NO_RESOLVED_URL"

        r_test = requests.get(
            f"http://127.0.0.1:{bridge.port}/snapshot/local-test.jpg?token={bridge.token}",
            timeout=2,
        )
        assert r_test.status_code == 200
        assert r_test.content[:3] == b"\xff\xd8\xff"
        with Image.open(io.BytesIO(r_test.content)) as img:
            assert img.size == (296, 240)
    finally:
        bridge.stop()
