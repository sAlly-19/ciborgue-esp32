from __future__ import annotations

import base64
import io
import json
import socket
import subprocess
import threading
import time
import uuid
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any, Callable
from urllib.parse import parse_qs, urlparse

import requests
from PIL import Image, ImageChops, ImageOps
from requests.auth import HTTPBasicAuth, HTTPDigestAuth

from app.camera_discovery import (
    list_local_webcams,
    probe_camera_protocol,
    render_test_pattern_jpeg,
)
from app.logging_service import get_logger
from app.secure_store import SecureLocalStore


def extract_mjpeg_frames(buf: bytearray) -> list[bytes]:
    """Extrai quadros JPEG completos (0xFFD8..0xFFD9) de um buffer continuo MJPEG."""
    frames: list[bytes] = []
    while True:
        soi = buf.find(b"\xff\xd8")
        if soi < 0:
            if len(buf) > 262144:
                buf.clear()
            break
        if soi > 0:
            del buf[:soi]
        eoi = buf.find(b"\xff\xd9", 2)
        if eoi < 0:
            if len(buf) > 524288:
                buf.clear()
            break
        frames.append(bytes(buf[: eoi + 2]))
        del buf[: eoi + 2]
    return frames


class _ContinuousCameraWorker:
    """Worker continuo em background com ffmpeg MJPEG e desligamento automatico por ociosidade."""

    def __init__(
        self,
        cam_id: str,
        source_url: str,
        source_kind: str,
        transport: str = "tcp",
        idle_timeout_s: float = 20.0,
    ):
        self.cam_id = cam_id
        self.source_url = source_url
        self.source_kind = source_kind
        self.transport = "udp" if str(transport).lower() == "udp" else "tcp"
        self.idle_timeout_s = idle_timeout_s

        self._lock = threading.Lock()
        self._frame_event = threading.Event()
        self._running = False
        self._thread: threading.Thread | None = None
        self._proc: subprocess.Popen | None = None

        self.latest_frame: bytes | None = None
        self.latest_ts: float = 0.0
        self.last_touch_ts: float = time.monotonic()
        self.last_error: str = ""

    def touch(self):
        with self._lock:
            self.last_touch_ts = time.monotonic()
            need_start = not self._running
        if need_start:
            self.start()

    def is_idle_expired(self, now: float | None = None) -> bool:
        now = time.monotonic() if now is None else now
        with self._lock:
            return self._running and (now - self.last_touch_ts) > self.idle_timeout_s

    def get_recent_frame(self, max_age_s: float = 4.0) -> bytes | None:
        with self._lock:
            if self.latest_frame and (time.monotonic() - self.latest_ts) <= max_age_s:
                return self.latest_frame
        return None

    def wait_for_frame(self, timeout_s: float = 4.5) -> bytes | None:
        existing = self.get_recent_frame(max_age_s=4.0)
        if existing:
            return existing
        self._frame_event.wait(timeout=timeout_s)
        return self.get_recent_frame(max_age_s=6.0)

    def start(self):
        with self._lock:
            if self._running:
                return
            self._running = True
            self.last_touch_ts = time.monotonic()
            self._thread = threading.Thread(target=self._run_loop, daemon=True)
            self._thread.start()

    def stop(self):
        with self._lock:
            self._running = False
            proc = self._proc
            self._proc = None
        if proc is not None:
            try:
                proc.terminate()
                proc.wait(timeout=0.6)
            except Exception:
                try:
                    proc.kill()
                except Exception:
                    pass
            for pipe in (proc.stdout, proc.stderr):
                if pipe is not None:
                    try:
                        pipe.close()
                    except Exception:
                        pass
        self._frame_event.set()

    def _build_cmd(self, transport: str) -> list[str]:
        if self.source_kind == "webcam":
            dev_name = self.source_url[len("webcam://"):].strip()
            return [
                "ffmpeg",
                "-hide_banner",
                "-loglevel",
                "error",
                "-f",
                "dshow",
                "-i",
                f"video={dev_name}",
                "-r",
                "2",
                "-vf",
                "scale=296:240:force_original_aspect_ratio=increase,crop=296:240",
                "-q:v",
                "6",
                "-f",
                "image2pipe",
                "-vcodec",
                "mjpeg",
                "-",
            ]
        return [
            "ffmpeg",
            "-hide_banner",
            "-loglevel",
            "error",
            "-fflags",
            "nobuffer",
            "-analyzeduration",
            "1000000",
            "-probesize",
            "1000000",
            "-rtsp_transport",
            transport,
            "-i",
            self.source_url,
            "-r",
            "2",
            "-vf",
            "scale=296:240:force_original_aspect_ratio=increase,crop=296:240",
            "-q:v",
            "6",
            "-f",
            "image2pipe",
            "-vcodec",
            "mjpeg",
            "-",
        ]

    def _run_loop(self):
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
        tried_udp_fallback = False
        cur_transport = self.transport

        while True:
            with self._lock:
                if not self._running or (time.monotonic() - self.last_touch_ts) > self.idle_timeout_s:
                    self._running = False
                    break

            got_frame_this_run = False
            proc: subprocess.Popen | None = None
            err_lines: deque[str] = deque(maxlen=4)

            try:
                proc = subprocess.Popen(
                    self._build_cmd(cur_transport),
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    bufsize=0,
                    creationflags=creationflags,
                )
                with self._lock:
                    if not self._running:
                        proc.terminate()
                        break
                    self._proc = proc

                def _drain_stderr(p=proc, sink=err_lines):
                    if p.stderr is None:
                        return
                    try:
                        for raw_line in iter(p.stderr.readline, b""):
                            txt = raw_line.decode("utf-8", errors="ignore").strip()
                            if txt:
                                sink.append(txt)
                    except Exception:
                        pass

                threading.Thread(target=_drain_stderr, daemon=True).start()

                buf = bytearray()
                while True:
                    with self._lock:
                        if not self._running or (time.monotonic() - self.last_touch_ts) > self.idle_timeout_s:
                            break
                    if proc.stdout is None:
                        break
                    chunk = proc.stdout.read1(4096) if hasattr(proc.stdout, "read1") else proc.stdout.read(4096)
                    if not chunk:
                        break
                    buf.extend(chunk)
                    for frame in extract_mjpeg_frames(buf):
                        if len(frame) > 200:
                            got_frame_this_run = True
                            with self._lock:
                                self.latest_frame = frame
                                self.latest_ts = time.monotonic()
                                self.last_error = ""
                            self._frame_event.set()
            except Exception as exc:
                with self._lock:
                    self.last_error = str(exc)
            finally:
                with self._lock:
                    self._proc = None
                if proc is not None:
                    try:
                        proc.terminate()
                        proc.wait(timeout=0.5)
                    except Exception:
                        try:
                            proc.kill()
                        except Exception:
                            pass
                    for pipe in (proc.stdout, proc.stderr):
                        if pipe is not None:
                            try:
                                pipe.close()
                            except Exception:
                                pass

            if not got_frame_this_run:
                err_txt = " | ".join(err_lines) if err_lines else "Stream RTSP/Webcam nao retornou frames"
                with self._lock:
                    self.last_error = err_txt
                if self.source_kind == "rtsp" and cur_transport == "tcp" and not tried_udp_fallback:
                    tried_udp_fallback = True
                    cur_transport = "udp"
                    continue

            with self._lock:
                if not self._running or (time.monotonic() - self.last_touch_ts) > self.idle_timeout_s:
                    self._running = False
                    break

            time.sleep(1.0)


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
        self._workers: dict[str, _ContinuousCameraWorker] = {}
        self._last_error: dict[str, tuple[str, str]] = {}
        self._last_err_log_ts: dict[str, float] = {}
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
        self._stop_all_workers()
        if self._httpd:
            try:
                self._httpd.shutdown()
                self._httpd.server_close()
            except Exception:
                pass
            self._httpd = None

    def _stop_worker(self, cam_id: str):
        with self._lock:
            worker = self._workers.pop(cam_id, None)
        if worker is not None:
            worker.stop()

    def _stop_all_workers(self):
        with self._lock:
            workers = list(self._workers.values())
            self._workers.clear()
        for worker in workers:
            worker.stop()

    def _reap_idle_workers(self):
        now = time.monotonic()
        expired: list[tuple[str, _ContinuousCameraWorker]] = []
        with self._lock:
            for cid, worker in list(self._workers.items()):
                if worker.is_idle_expired(now):
                    expired.append((cid, self._workers.pop(cid)))
        for _cid, worker in expired:
            worker.stop()

    def _record_error(self, cam_id: str, code: str, message: str):
        self._last_error[cam_id] = (code, message)
        now = time.monotonic()
        if (now - self._last_err_log_ts.get(cam_id, 0.0)) >= 30.0:
            self._last_err_log_ts[cam_id] = now
            self.logger.warning(
                "camera_bridge",
                "capture_error",
                message,
                meta={"cam_id": cam_id, "code": code},
            )

    def get_last_error(self, cam_id: str) -> tuple[str, str]:
        return self._last_error.get(cam_id, ("CAPTURE_FAILED", "Nao foi possivel capturar quadro da camera."))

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
                    jpg = bridge.capture_snapshot(cam_id, force_fresh=False, allow_probe=False)
                    if not jpg:
                        err_code, _ = bridge.get_last_error(cam_id)
                        self.send_response(503)
                        self.send_header("X-Bridge-Error", err_code or "CAPTURE_FAILED")
                        self.send_header("Content-Length", "0")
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
            "rtsp_transport": str(cam_data.get("rtsp_transport", "tcp") or "tcp").strip().lower(),
            "sentinel": bool(cam_data.get("sentinel", False)),
            "patrol_included": bool(cam_data.get("patrol_included", True)),
            "custom_url": str(cam_data.get("custom_url", "")).strip(),
            "resolved_url": str(cam_data.get("resolved_url", "")).strip(),
        }

        with self._lock:
            existing = next((dict(c) for c in self._cameras if c.get("id") == cam_id), None)

        if existing:
            if not item["password"] and existing.get("password"):
                item["password"] = existing["password"]
            same_endpoint = (
                item["ip"] == existing.get("ip", "")
                and item["username"] == existing.get("username", "")
                and item["password"] == existing.get("password", "")
                and item["custom_url"] == existing.get("custom_url", "")
                and item["port_http"] == existing.get("port_http", 80)
                and item["port_rtsp"] == existing.get("port_rtsp", 554)
            )
            if same_endpoint and not item["resolved_url"] and existing.get("resolved_url"):
                item["resolved_url"] = existing["resolved_url"]
                item["mode"] = existing.get("mode", item["mode"])
                if existing.get("rtsp_transport"):
                    item["rtsp_transport"] = existing["rtsp_transport"]

        custom_low = item["custom_url"].lower()
        if custom_low == "test://pattern":
            item["mode"] = "PC_BRIDGE_TEST"
            item["resolved_url"] = "test://pattern"
        elif custom_low.startswith("webcam://"):
            item["mode"] = "PC_BRIDGE_WEBCAM"
            item["resolved_url"] = item["custom_url"]
        elif not item["resolved_url"] and (item["ip"] or item["custom_url"]):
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
                if probe.get("rtsp_transport"):
                    item["rtsp_transport"] = probe["rtsp_transport"]
            else:
                self._record_error(
                    cam_id,
                    str(probe.get("error_code") or "PROBE_FAILED"),
                    str(probe.get("summary") or "Falha ao validar protocolo da camera."),
                )

        self._stop_worker(cam_id)
        with self._lock:
            idx = next((i for i, c in enumerate(self._cameras) if c.get("id") == cam_id), -1)
            if idx >= 0:
                self._cameras[idx] = item
            else:
                self._cameras.append(item)
            self.store.save_cameras(self._cameras)

        return dict(item)

    def remove_camera(self, cam_id: str) -> bool:
        self._stop_worker(cam_id)
        with self._lock:
            before = len(self._cameras)
            self._cameras = [c for c in self._cameras if c.get("id") != cam_id]
            changed = len(self._cameras) != before
            if changed:
                self.store.save_cameras(self._cameras)
        return changed

    def add_local_test_or_webcam(self) -> tuple[dict[str, Any], str]:
        """Cadastra a webcam local (se conectada) ou uma Camera de Teste 296x240 na Bridge."""
        webcams = list_local_webcams()
        if webcams:
            dev = webcams[0]
            saved = self.upsert_camera({
                "id": "local-webcam",
                "name": f"Webcam ({dev[:18]})",
                "mode": "PC_BRIDGE_WEBCAM",
                "custom_url": f"webcam://{dev}",
                "resolved_url": f"webcam://{dev}",
            })
            return saved, f"Webcam local '{dev}' adicionada na Bridge 296x240."

        saved = self.upsert_camera({
            "id": "local-test",
            "name": "Teste Local 296x240",
            "mode": "PC_BRIDGE_TEST",
            "custom_url": "test://pattern",
            "resolved_url": "test://pattern",
        })
        return saved, "Camera de Teste Local 296x240 adicionada (nenhuma webcam fisica detectada)."

    def warm_camera(self, cam_id: str):
        cam = self.get_camera(cam_id)
        if not cam:
            return
        url = str(cam.get("resolved_url") or cam.get("custom_url") or "").strip()
        low = url.lower()
        if low.startswith("rtsp://") or low.startswith("webcam://"):
            self._get_or_start_worker(cam_id, url, str(cam.get("rtsp_transport") or "tcp"))

    def _get_or_start_worker(self, cam_id: str, url: str, transport: str) -> _ContinuousCameraWorker:
        kind = "webcam" if url.lower().startswith("webcam://") else "rtsp"
        with self._lock:
            worker = self._workers.get(cam_id)
            if worker is None or worker.source_url != url:
                if worker is not None:
                    worker.stop()
                worker = _ContinuousCameraWorker(cam_id, url, kind, transport=transport)
                self._workers[cam_id] = worker
        worker.touch()
        return worker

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

    def capture_snapshot(self, cam_id: str, force_fresh: bool = False, allow_probe: bool = True) -> bytes | None:
        cam = self.get_camera(cam_id)
        if not cam:
            self._record_error(cam_id, "CAM_NOT_FOUND", "Camera nao cadastrada.")
            return None

        url = str(cam.get("resolved_url") or cam.get("custom_url") or "").strip()
        if url.lower() == "test://pattern":
            t0 = time.monotonic()
            tft_jpg = render_test_pattern_jpeg(cam.get("name", "Teste Local 296x240"))
            self._last_error.pop(cam_id, None)
            self._frame_cache[cam_id] = (time.monotonic(), tft_jpg)
            if self.on_frame_ready:
                try:
                    self.on_frame_ready(cam_id, tft_jpg)
                except Exception:
                    pass
            self.logger.debug(
                "camera_bridge",
                "capture_snapshot",
                "Quadro de teste 296x240 gerado",
                duration_ms=(time.monotonic() - t0) * 1000.0,
                meta={"cam_id": cam_id, "bytes": len(tft_jpg)},
            )
            return tft_jpg

        if not force_fresh:
            cached = self._frame_cache.get(cam_id)
            if cached and (time.monotonic() - cached[0]) < 0.8:
                return cached[1]

        t0 = time.monotonic()
        raw_jpg: bytes | None = None

        if not url:
            if not allow_probe:
                if cam_id not in self._last_error:
                    self._record_error(
                        cam_id,
                        "NO_RESOLVED_URL",
                        "Camera sem URL validada. Clique em 'Testar Protocolo' e salve antes de enviar ao visor.",
                    )
                else:
                    code, msg = self._last_error[cam_id]
                    self._record_error(cam_id, code, msg)
                return None

            if cam.get("ip") or cam.get("custom_url"):
                probe = probe_camera_protocol(
                    ip=cam.get("ip", ""),
                    username=cam.get("username", ""),
                    password=cam.get("password", ""),
                    port_http=int(cam.get("port_http", 80)),
                    port_rtsp=int(cam.get("port_rtsp", 554)),
                    custom_url=cam.get("custom_url", ""),
                )
                if probe.get("ok"):
                    url = probe["resolved_url"]
                    raw_jpg = probe["snapshot_bytes"]
                    with self._lock:
                        for c in self._cameras:
                            if c.get("id") == cam_id:
                                c["mode"] = probe["mode"]
                                c["resolved_url"] = url
                                if probe.get("rtsp_transport"):
                                    c["rtsp_transport"] = probe["rtsp_transport"]
                        self.store.save_cameras(self._cameras)
                else:
                    self._record_error(
                        cam_id,
                        str(probe.get("error_code") or "PROBE_FAILED"),
                        str(probe.get("summary") or "Falha ao validar protocolo da camera."),
                    )
                    return None

        if raw_jpg is None and url:
            low = url.lower()
            if low.startswith("rtsp://") or low.startswith("webcam://"):
                worker = self._get_or_start_worker(cam_id, url, str(cam.get("rtsp_transport") or "tcp"))
                if not force_fresh:
                    raw_jpg = worker.get_recent_frame(max_age_s=4.0)
                if raw_jpg is None:
                    raw_jpg = worker.wait_for_frame(timeout_s=4.5)
                if raw_jpg is None:
                    self._record_error(
                        cam_id,
                        "FFMPEG_TIMEOUT",
                        worker.last_error or "Sem quadro disponivel no stream RTSP/Webcam.",
                    )
                    return None
            else:
                user = cam.get("username", "")
                pw = cam.get("password", "")
                last_http_err = "Falha de conexao HTTP com a camera."
                for auth in ([HTTPBasicAuth(user, pw), HTTPDigestAuth(user, pw)] if user else [None]):
                    try:
                        resp = requests.get(url, auth=auth, timeout=2.2)
                        if resp.status_code == 200 and resp.content[:3] == b"\xff\xd8\xff":
                            raw_jpg = resp.content
                            break
                        last_http_err = f"HTTP {resp.status_code} ao buscar snapshot da camera."
                    except Exception as exc:
                        last_http_err = f"Erro HTTP ao buscar snapshot: {exc}"
                        continue
                if raw_jpg is None:
                    self._record_error(cam_id, "CAM_UNREACHABLE", last_http_err)
                    return None

        if not raw_jpg:
            self._record_error(cam_id, "CAPTURE_FAILED", "Nenhum quadro capturado.")
            return None

        try:
            tft_jpg = resize_jpeg_for_tft(raw_jpg, (296, 240))
        except Exception as exc:
            self._record_error(cam_id, "JPEG_RESIZE_ERR", f"Erro ao redimensionar frame: {exc}")
            return None

        self._last_error.pop(cam_id, None)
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
            self._reap_idle_workers()
            now = time.monotonic()
            if self.sentinel_enabled:
                for cam in self.list_cameras():
                    if not self._running:
                        break
                    if not cam.get("sentinel"):
                        continue
                    cid = cam["id"]
                    jpg = self.capture_snapshot(cid, force_fresh=True, allow_probe=False)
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
                    jpg = self.capture_snapshot(cam["id"], force_fresh=True, allow_probe=False)
                    if jpg and self.on_patrol_switch:
                        try:
                            self.on_patrol_switch(cam, jpg)
                        except Exception:
                            pass

            time.sleep(2.0)
