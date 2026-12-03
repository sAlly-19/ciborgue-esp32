from __future__ import annotations

import base64
import io
import json
import socket
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any, Callable
from urllib.parse import parse_qs, urlparse

import requests
from PIL import Image, ImageChops, ImageOps
from requests.auth import HTTPBasicAuth, HTTPDigestAuth

from app.camera_discovery import capture_rtsp_frame_ffmpeg, probe_camera_protocol
from app.logging_service import get_logger
from app.secure_store import SecureLocalStore


def resize_jpeg_for_tft(raw_bytes: bytes, size: tuple[int, int] = (296, 240), quality: int = 74) -> bytes:
    """Converte e redimensiona qualquer imagem valida para JPEG 296x240 compacto para PSRAM do ESP32-S3."""
    with Image.open(io.BytesIO(raw_bytes)) as img:
        rgb = img.convert("RGB")
        fitted = ImageOps.fit(rgb, size, method=Image.Resampling.BILINEAR)
        q = quality
        for _ in range(3):
            out = io.BytesIO()
            fitted.save(out, format="JPEG", quality=q, optimize=True)
            data = out.getvalue()
            if len(data) <= 32 * 1024 or q <= 45:
                return data
            q -= 12
        return data


def compute_frame_motion_score(prev_jpeg: bytes, curr_jpeg: bytes) -> float:
    """Calcula diferenca percentual media (0..100) entre dois frames JPEG para o Modo Sentinela."""
    if not prev_jpeg or not curr_jpeg:
        return 0.0
    try:
        with Image.open(io.BytesIO(prev_jpeg)) as p_img, Image.open(io.BytesIO(curr_jpeg)) as c_img:
            p_gray = p_img.convert("L").resize((64, 48), Image.Resampling.BILINEAR)
            c_gray = c_img.convert("L").resize((64, 48), Image.Resampling.BILINEAR)
            diff = ImageChops.difference(p_gray, c_gray)
            hist_data = list(diff.get_flattened_data() if hasattr(diff, "get_flattened_data") else diff.getdata())
            if not hist_data:
                return 0.0
            mean_diff = sum(hist_data) / float(len(hist_data))
            return round((mean_diff / 255.0) * 100.0, 2)
    except Exception:
        return 0.0


def _detect_lan_ip() -> str:
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.connect(("8.8.8.8", 80))
            return s.getsockname()[0]
        finally:
            s.close()
    except Exception:
        return "127.0.0.1"


class CameraBridgeService:
    """Bridge local HTTPS/HTTP tokenizada para RTSP->JPEG 296x240, Gemini Vision, Sentinela e Ronda."""

    def __init__(
        self,
        store: SecureLocalStore | None = None,
        port: int = 8765,
        on_frame_ready: Callable[[str, bytes], None] | None = None,
        on_event_logged: Callable[[dict[str, Any]], None] | None = None,
        on_sentinel_alert: Callable[[dict[str, Any], bytes, float], None] | None = None,
        on_patrol_switch: Callable[[dict[str, Any], bytes], None] | None = None,
    ):
        self.store = store or SecureLocalStore()
        self.logger = get_logger()
        self.requested_port = port
        self.port = port
        self.token = self.store.get_or_create_bridge_token()

        self.on_frame_ready = on_frame_ready
        self.on_event_logged = on_event_logged
        self.on_sentinel_alert = on_sentinel_alert
        self.on_patrol_switch = on_patrol_switch

        self._lock = threading.Lock()
        self._cameras: list[dict[str, Any]] = self.store.get_cameras()
        self._events: list[dict[str, Any]] = []
        self._frame_cache: dict[str, tuple[float, bytes]] = {}
        self._prev_sentinel_frame: dict[str, bytes] = {}
        self._last_alert_ts: dict[str, float] = {}
        self._last_vision_ts: dict[str, float] = {}

        self.sentinel_enabled = False
        self.sentinel_threshold = 12.0
        self.patrol_enabled = False
        self.patrol_interval_s = 10
        self._patrol_idx = 0
        self._last_patrol_ts = 0.0

        self._httpd: ThreadingHTTPServer | None = None
        self._http_thread: threading.Thread | None = None
        self._bg_thread: threading.Thread | None = None
        self._running = False

    def start(self):
        if self._running:
            return
        self._running = True
        self._start_http_server()
        self._bg_thread = threading.Thread(target=self._background_loop, daemon=True)
        self._bg_thread.start()

    def stop(self):
        self._running = False
        if self._httpd:
            try:
                self._httpd.shutdown()
                self._httpd.server_close()
            except Exception:
                pass
            self._httpd = None

    def _start_http_server(self):
        bridge = self

        class _BridgeHandler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: Any):
                return

            def do_GET(self):
                parsed = urlparse(self.path)
                qs = parse_qs(parsed.query)
                hdr_tok = self.headers.get("X-Bridge-Token", "")
                qry_tok = (qs.get("token") or [""])[0]
                if parsed.path == "/health":
                    body = json.dumps({"ok": True, "cameras": len(bridge.list_cameras())}).encode("utf-8")
                    self.send_response(200)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    return

                if hdr_tok != bridge.token and qry_tok != bridge.token:
                    self.send_response(401)
                    self.end_headers()
                    return

                if parsed.path.startswith("/snapshot/") and parsed.path.endswith(".jpg"):
                    cam_id = parsed.path[len("/snapshot/"):-len(".jpg")].strip("/")
                    jpg = bridge.capture_snapshot(cam_id)
                    if not jpg:
                        self.send_response(503)
                        self.end_headers()
                        return
                    self.send_response(200)
                    self.send_header("Content-Type", "image/jpeg")
                    self.send_header("Cache-Control", "no-store")
                    self.send_header("Content-Length", str(len(jpg)))
                    self.end_headers()
                    self.wfile.write(jpg)
                    return

                self.send_response(404)
                self.end_headers()

        for candidate_port in (self.requested_port, 0):
            try:
                self._httpd = ThreadingHTTPServer(("0.0.0.0", candidate_port), _BridgeHandler)
                self.port = int(self._httpd.server_address[1])
                self._http_thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
                self._http_thread.start()
                self.logger.info("camera_bridge", "start_http", "Bridge HTTP de cameras iniciada", meta={"port": self.port})
                return
            except OSError:
                continue

    def get_bridge_snapshot_url(self, cam_id: str, lan_host: str | None = None) -> str:
        host = lan_host or _detect_lan_ip()
        return f"http://{host}:{self.port}/snapshot/{cam_id}.jpg?token={self.token}"

    def list_cameras(self, include_secrets: bool = False) -> list[dict[str, Any]]:
        with self._lock:
            out: list[dict[str, Any]] = []
            for cam in self._cameras:
                item = dict(cam)
                if not include_secrets:
                    item.pop("password", None)
                    item.pop("resolved_url", None)
                out.append(item)
            return out

    def get_camera(self, cam_id: str) -> dict[str, Any] | None:
        with self._lock:
            for cam in self._cameras:
                if cam.get("id") == cam_id:
                    return dict(cam)
        return None

    def upsert_camera(self, cam_data: dict[str, Any]) -> dict[str, Any]:
        cam_id = str(cam_data.get("id", "") or "").strip() or f"cam-{uuid.uuid4().hex[:6]}"
        item = {
            "id": cam_id,
            "name": str(cam_data.get("name", "Camera")).strip() or "Camera",
            "ip": str(cam_data.get("ip", "")).strip(),
            "username": str(cam_data.get("username", "")).strip(),
            "password": str(cam_data.get("password", "") or ""),
            "mode": str(cam_data.get("mode", "ESP32_DIRECT_JPEG")).strip(),
            "port_http": int(cam_data.get("port_http", 80) or 80),
            "port_rtsp": int(cam_data.get("port_rtsp", 554) or 554),
            "sentinel": bool(cam_data.get("sentinel", False)),
            "patrol_included": bool(cam_data.get("patrol_included", True)),
            "custom_url": str(cam_data.get("custom_url", "")).strip(),
            "resolved_url": str(cam_data.get("resolved_url", "")).strip(),
        }

        if not item["resolved_url"] and item["ip"]:
            probe = probe_camera_protocol(
                ip=item["ip"],
                username=item["username"],
                password=item["password"],
                port_http=item["port_http"],
                port_rtsp=item["port_rtsp"],
                custom_url=item["custom_url"],
            )
            if probe.get("ok"):
                item["mode"] = probe["mode"]
                item["resolved_url"] = probe["resolved_url"]

        with self._lock:
            idx = next((i for i, c in enumerate(self._cameras) if c.get("id") == cam_id), -1)
            if idx >= 0:
                if not item["password"] and self._cameras[idx].get("password"):
                    item["password"] = self._cameras[idx]["password"]
                self._cameras[idx] = item
            else:
                self._cameras.append(item)
            self.store.save_cameras(self._cameras)

        return dict(item)

    def remove_camera(self, cam_id: str) -> bool:
        with self._lock:
            before = len(self._cameras)
            self._cameras = [c for c in self._cameras if c.get("id") != cam_id]
            changed = len(self._cameras) != before
            if changed:
                self.store.save_cameras(self._cameras)
        return changed

    def export_esp_profiles(self) -> list[dict[str, Any]]:
        """Prepara perfis enxutos para o ESP32-S3 (HTTP direto quando possivel, senao Bridge URL)."""
        lan_ip = _detect_lan_ip()
        profiles: list[dict[str, Any]] = []
        with self._lock:
            for cam in self._cameras[:4]:
                cid = cam["id"]
                mode = cam.get("mode", "PC_BRIDGE_RTSP")
                resolved = str(cam.get("resolved_url", "") or "")
                direct_ok = mode == "ESP32_DIRECT_JPEG" and resolved.startswith("http://") and not cam.get("password")
                snapshot_url = resolved if direct_ok else self.get_bridge_snapshot_url(cid, lan_host=lan_ip)
                profiles.append({
                    "id": cid,
                    "name": cam.get("name", cid)[:24],
                    "snapshot_url": snapshot_url,
                    "mode": "DIRECT" if direct_ok else "BRIDGE",
                    "sentinel": bool(cam.get("sentinel", False)),
                })
        return profiles

    def capture_snapshot(self, cam_id: str, force_fresh: bool = False) -> bytes | None:
        cam = self.get_camera(cam_id)
        if not cam:
            return None

        if not force_fresh:
            cached = self._frame_cache.get(cam_id)
            if cached and (time.monotonic() - cached[0]) < 0.45:
                return cached[1]

        t0 = time.monotonic()
        url = str(cam.get("resolved_url") or cam.get("custom_url") or "").strip()
        raw_jpg: bytes | None = None

        if not url and cam.get("ip"):
            probe = probe_camera_protocol(
                ip=cam["ip"],
                username=cam.get("username", ""),
                password=cam.get("password", ""),
                port_http=int(cam.get("port_http", 80)),
                port_rtsp=int(cam.get("port_rtsp", 554)),
            )
            if probe.get("ok"):
                url = probe["resolved_url"]
                raw_jpg = probe["snapshot_bytes"]
                with self._lock:
                    for c in self._cameras:
                        if c.get("id") == cam_id:
                            c["mode"] = probe["mode"]
                            c["resolved_url"] = url
                    self.store.save_cameras(self._cameras)

        if raw_jpg is None and url:
            if url.lower().startswith("rtsp://"):
                raw_jpg = capture_rtsp_frame_ffmpeg(url, timeout=5.0)
            else:
                user = cam.get("username", "")
                pw = cam.get("password", "")
                for auth in ([HTTPBasicAuth(user, pw), HTTPDigestAuth(user, pw)] if user else [None]):
                    try:
                        resp = requests.get(url, auth=auth, timeout=2.2)
                        if resp.status_code == 200 and resp.content[:3] == b"\xff\xd8\xff":
                            raw_jpg = resp.content
                            break
                    except Exception:
                        continue

        if not raw_jpg:
            return None

        try:
            tft_jpg = resize_jpeg_for_tft(raw_jpg, (296, 240))
        except Exception as exc:
            self.logger.warning("camera_bridge", "resize_jpeg", f"Erro ao redimensionar frame: {exc}", meta={"cam_id": cam_id})
            return None

        self._frame_cache[cam_id] = (time.monotonic(), tft_jpg)
        dur = (time.monotonic() - t0) * 1000.0
        self.logger.debug("camera_bridge", "capture_snapshot", "Snapshot capturado", duration_ms=dur, meta={"cam_id": cam_id, "bytes": len(tft_jpg)})
        if self.on_frame_ready:
            try:
                self.on_frame_ready(cam_id, tft_jpg)
            except Exception:
                pass
        return tft_jpg

    def record_event(self, cam_id: str, cam_name: str, kind: str, summary: str, score: float = 0.0) -> dict[str, Any]:
        ev = {
            "ts": time.strftime("%H:%M:%S"),
            "cam_id": cam_id,
            "cam_name": cam_name,
            "kind": kind,
            "summary": summary,
            "score": score,
        }
        with self._lock:
            self._events.insert(0, ev)
            self._events = self._events[:50]
        if self.on_event_logged:
            try:
                self.on_event_logged(ev)
            except Exception:
                pass
        return ev

    def get_events(self) -> list[dict[str, Any]]:
        with self._lock:
            return list(self._events)

    def analyze_with_gemini_vision(
        self,
        cam_id: str,
        api_key: str,
        question: str = "Descreva em portugues, em 1 ou 2 frases curtas, quem ou o que aparece nesta camera.",
    ) -> dict[str, Any]:
        cam = self.get_camera(cam_id)
        if not cam:
            return {"ok": False, "text": "Camera nao encontrada.", "emotion": "CONFUSED"}
        if not (api_key or "").strip():
            return {"ok": False, "text": "Configure a Gemini API Key para usar o Vigia Inteligente.", "emotion": "SAD"}

        jpg = self.capture_snapshot(cam_id, force_fresh=True)
        if not jpg:
            return {"ok": False, "text": "Nao foi possivel capturar quadro da camera.", "emotion": "SAD"}

        b64 = base64.b64encode(jpg).decode("ascii")
        url = f"https://generativelanguage.googleapis.com/v1beta/models/gemini-3.1-flash-lite:generateContent?key={api_key.strip()}"
        payload = {
            "contents": [
                {
                    "role": "user",
                    "parts": [
                        {"text": question},
                        {"inline_data": {"mime_type": "image/jpeg", "data": b64}},
                    ],
                }
            ],
            "generationConfig": {"maxOutputTokens": 120, "temperature": 0.35},
        }
        t0 = time.monotonic()
        try:
            resp = requests.post(url, json=payload, timeout=8.0)
            dur = (time.monotonic() - t0) * 1000.0
            if resp.status_code != 200:
                self.logger.warning("camera_bridge", "gemini_vision", f"Gemini Vision HTTP {resp.status_code}", duration_ms=dur)
                return {"ok": False, "text": f"Gemini Vision retornou HTTP {resp.status_code}.", "emotion": "SAD"}
            data = resp.json()
            parts = data.get("candidates", [{}])[0].get("content", {}).get("parts", [])
            txt = "".join(p.get("text", "") for p in parts if isinstance(p, dict)).strip()
            if not txt:
                txt = "Imagem analisada sem detalhes relevantes."
            self.record_event(cam_id, cam["name"], "VISION", txt)
            self.logger.info("camera_bridge", "gemini_vision", "Analise Gemini Vision concluida", duration_ms=dur, meta={"cam_id": cam_id})
            return {"ok": True, "text": txt, "emotion": "CURIOUS", "snapshot": jpg}
        except Exception as exc:
            self.logger.error("camera_bridge", "gemini_vision", f"Erro no Gemini Vision: {exc}", status="error")
            return {"ok": False, "text": "Falha de conexao ao consultar Gemini Vision.", "emotion": "SAD"}

    def _background_loop(self):
        while self._running:
            now = time.monotonic()
            if self.sentinel_enabled:
                for cam in self.list_cameras():
                    if not self._running:
                        break
                    if not cam.get("sentinel"):
                        continue
                    cid = cam["id"]
                    jpg = self.capture_snapshot(cid, force_fresh=True)
                    if not jpg:
                        continue
                    prev = self._prev_sentinel_frame.get(cid)
                    self._prev_sentinel_frame[cid] = jpg
                    if prev:
                        score = compute_frame_motion_score(prev, jpg)
                        last_al = self._last_alert_ts.get(cid, 0.0)
                        if score >= self.sentinel_threshold and (now - last_al) >= 20.0:
                            self._last_alert_ts[cid] = now
                            self.record_event(cid, cam["name"], "SENTINELA", f"Movimento detectado (indice {score:.1f}%)", score=score)
                            self.logger.warning("camera_bridge", "sentinel_motion", "Movimento detectado", meta={"cam_id": cid, "score": score})
                            if self.on_sentinel_alert:
                                try:
                                    self.on_sentinel_alert(cam, jpg, score)
                                except Exception:
                                    pass

            if self.patrol_enabled and (now - self._last_patrol_ts) >= max(4, int(self.patrol_interval_s)):
                cams = [c for c in self.list_cameras() if c.get("patrol_included", True)]
                if cams:
                    self._last_patrol_ts = now
                    cam = cams[self._patrol_idx % len(cams)]
                    self._patrol_idx += 1
                    jpg = self.capture_snapshot(cam["id"], force_fresh=True)
                    if jpg and self.on_patrol_switch:
                        try:
                            self.on_patrol_switch(cam, jpg)
                        except Exception:
                            pass

            time.sleep(2.0)
