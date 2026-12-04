from __future__ import annotations

import io
import ipaddress
import re
import socket
import subprocess
import time
import uuid
import xml.etree.ElementTree as ET
from concurrent.futures import ThreadPoolExecutor, as_completed
from typing import Any
from urllib.parse import urlparse, urlunparse

import requests
from PIL import Image, ImageDraw
from requests.auth import HTTPBasicAuth, HTTPDigestAuth

from app.logging_service import get_logger

WS_DISCOVERY_ADDR = ("239.255.255.250", 3702)

_WS_PROBE_TEMPLATE = """<?xml version="1.0" encoding="UTF-8"?>
<e:Envelope xmlns:e="http://www.w3.org/2003/05/soap-envelope"
            xmlns:w="http://schemas.xmlsoap.org/ws/2004/08/addressing"
            xmlns:d="http://schemas.xmlsoap.org/ws/2005/04/discovery"
            xmlns:dn="http://www.onvif.org/ver10/network/wsdl">
  <e:Header>
    <w:MessageID>uuid:{msg_id}</w:MessageID>
    <w:To e:mustUnderstand="true">urn:schemas-xmlsoap-org:ws:2005:04:discovery</w:To>
    <w:Action a:mustUnderstand="true" xmlns:a="http://schemas.xmlsoap.org/ws/2004/08/addressing">http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</w:Action>
  </e:Header>
  <e:Body>
    <d:Probe>
      <d:Types>dn:NetworkVideoTransmitter</d:Types>
    </d:Probe>
  </e:Body>
</e:Envelope>"""

HTTP_SNAPSHOT_CANDIDATES = (
    "/snapshot.jpg",
    "/jpg/image.jpg",
    "/onvif-http/snapshot",
    "/cgi-bin/snapshot.cgi",
    "/ISAPI/Streaming/channels/101/picture",
    "/capture",
    "/snap.jpg",
)

RTSP_STREAM_CANDIDATES = (
    "/onvif1",
    "/onvif2",
    "/stream1",
    "/stream2",
    "/live/ch0",
    "/live/ch1",
    "/live/ch00_1",
    "/live/ch00_0",
    "/11",
    "/12",
    "/Streaming/Channels/101",
    "/Streaming/Channels/102",
    "/h264Preview_01_sub",
    "/h264Preview_01_main",
    "/cam/realmonitor?channel=1&subtype=1",
    "/",
)

RTSP_UDP_FALLBACK_CANDIDATES = ("/onvif1", "/onvif2", "/stream1", "/live/ch0", "/")


def _inject_url_credentials(url: str, username: str, password: str) -> str:
    if not username:
        return url
    parsed = urlparse(url)
    host = parsed.hostname or ""
    port = f":{parsed.port}" if parsed.port else ""
    auth = f"{username}:{password}@" if password else f"{username}@"
    netloc = f"{auth}{host}{port}"
    return urlunparse((parsed.scheme, netloc, parsed.path, parsed.params, parsed.query, parsed.fragment))


def parse_ws_discovery_xml(xml_text: str, sender_ip: str) -> dict[str, Any] | None:
    """Extrai metadados ONVIF (XAddrs, nome/hardware e IP) de resposta WS-Discovery."""
    if not xml_text or "<" not in xml_text:
        return None
    try:
        root = ET.fromstring(xml_text)
    except ET.ParseError:
        return None

    xaddrs_text = ""
    scopes_text = ""
    for elem in root.iter():
        tag = elem.tag.split("}")[-1]
        if tag == "XAddrs" and elem.text:
            xaddrs_text = elem.text.strip()
        elif tag == "Scopes" and elem.text:
            scopes_text = elem.text.strip()

    xaddrs = [item for item in xaddrs_text.split() if item.startswith("http")]
    resolved_ip = sender_ip
    if xaddrs:
        parsed = urlparse(xaddrs[0])
        if parsed.hostname:
            resolved_ip = parsed.hostname

    name = f"Camera {resolved_ip}"
    m_name = re.search(r"onvif://www\.onvif\.org/(?:name|hardware)/([^\s]+)", scopes_text)
    if m_name:
        candidate = requests.utils.unquote(m_name.group(1)).replace("_", " ").strip()
        if candidate:
            name = candidate[:40]

    return {
        "ip": resolved_ip,
        "name": name,
        "source": "ONVIF",
        "xaddrs": xaddrs,
        "ports": [80, 554],
    }


def discover_onvif_cameras(timeout: float = 1.6) -> list[dict[str, Any]]:
    """Envia probe WS-Discovery multicast UDP 3702 para detectar cameras ONVIF na LAN."""
    logger = get_logger()
    found: dict[str, dict[str, Any]] = {}
    probe_bytes = _WS_PROBE_TEMPLATE.format(msg_id=uuid.uuid4()).encode("utf-8")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    try:
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)
        sock.settimeout(timeout)
        sock.sendto(probe_bytes, WS_DISCOVERY_ADDR)

        deadline = socket.getdefaulttimeout()
        _ = deadline
        import time
        end_at = time.monotonic() + timeout
        while time.monotonic() < end_at:
            remaining = max(0.05, end_at - time.monotonic())
            sock.settimeout(remaining)
            try:
                data, addr = sock.recvfrom(8192)
            except socket.timeout:
                break
            parsed = parse_ws_discovery_xml(data.decode("utf-8", errors="ignore"), addr[0])
            if parsed:
                found[parsed["ip"]] = parsed
    except Exception as exc:
        logger.warning("camera_discovery", "onvif_probe", f"Erro na descoberta ONVIF: {exc}")
    finally:
        sock.close()

    results = list(found.values())
    logger.info("camera_discovery", "onvif_probe", "Descoberta ONVIF concluida", meta={"count": len(results)})
    return results


def _detect_local_prefix() -> str | None:
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.connect(("8.8.8.8", 80))
            local_ip = s.getsockname()[0]
        finally:
            s.close()
        net = ipaddress.ip_network(f"{local_ip}/24", strict=False)
        return str(net.network_address).rsplit(".", 1)[0]
    except Exception:
        return None


def _check_tcp_port(ip: str, port: int, timeout: float) -> bool:
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.settimeout(timeout)
    try:
        return sock.connect_ex((ip, port)) == 0
    except Exception:
        return False
    finally:
        sock.close()


def scan_subnet_cameras(
    subnet_prefix: str | None = None,
    ports: tuple[int, ...] = (554, 80, 8080, 8899),
    max_workers: int = 36,
    timeout: float = 0.22,
) -> list[dict[str, Any]]:
    """Combina ONVIF WS-Discovery com varredura TCP rapida de portas tipicas de cameras Wi-Fi."""
    logger = get_logger()
    by_ip: dict[str, dict[str, Any]] = {}
    for item in discover_onvif_cameras(timeout=1.3):
        by_ip[item["ip"]] = item

    prefix = subnet_prefix or _detect_local_prefix()
    if prefix:
        ips = [f"{prefix}.{last}" for last in range(1, 255)]
        open_map: dict[str, list[int]] = {}
        with ThreadPoolExecutor(max_workers=max_workers) as pool:
            futures = {
                pool.submit(_check_tcp_port, ip, port, timeout): (ip, port)
                for ip in ips
                for port in ports
            }
            for fut in as_completed(futures):
                ip, port = futures[fut]
                try:
                    if fut.result():
                        open_map.setdefault(ip, []).append(port)
                except Exception:
                    continue

        for ip, open_ports in open_map.items():
            # Prioriza dispositivos com RTSP (554) ou ONVIF/HTTP secundario (8899/8080)
            if 554 not in open_ports and 8899 not in open_ports and ip not in by_ip:
                continue
            existing = by_ip.get(ip)
            if existing:
                merged = sorted(set(existing.get("ports", [])) | set(open_ports))
                existing["ports"] = merged
            else:
                by_ip[ip] = {
                    "ip": ip,
                    "name": f"Camera {ip}",
                    "source": "SCAN_LAN",
                    "xaddrs": [],
                    "ports": sorted(open_ports),
                }

    results = sorted(by_ip.values(), key=lambda x: x["ip"])
    logger.info("camera_discovery", "scan_subnet", "Escaneamento de cameras concluido", meta={"count": len(results)})
    return results


def _is_valid_jpeg(raw: bytes) -> bool:
    return isinstance(raw, (bytes, bytearray)) and len(raw) > 200 and raw[:3] == b"\xff\xd8\xff"


def render_test_pattern_jpeg(label: str = "Teste Local 296x240", size: tuple[int, int] = (296, 240)) -> bytes:
    """Gera quadro JPEG 296x240 animado e leve (<18 KB) com relogio ao vivo para validar o Olho Magico."""
    w, h = size
    img = Image.new("RGB", (w, h), (9, 15, 28))
    draw = ImageDraw.Draw(img)

    # Barra superior estilo color bars para validar RGB565 no TFT
    bars = [
        (56, 189, 248),
        (250, 204, 21),
        (52, 211, 153),
        (244, 114, 182),
        (248, 113, 113),
        (167, 139, 250),
        (226, 232, 240),
    ]
    bw = max(1, w // len(bars))
    for i, col in enumerate(bars):
        x0 = i * bw
        x1 = w if i == len(bars) - 1 else (i + 1) * bw
        draw.rectangle([x0, 26, x1, 40], fill=col)

    # Grade discreta de calibracao
    for gx in range(24, w, 36):
        draw.line([(gx, 46), (gx, h - 30)], fill=(24, 38, 62), width=1)
    for gy in range(56, h - 30, 32):
        draw.line([(10, gy), (w - 10, gy)], fill=(24, 38, 62), width=1)

    draw.rectangle([8, 44, w - 8, h - 28], outline=(45, 72, 110), width=1)

    # Marcador de movimento horizontal animado (permite verificar atualizacao continua)
    now_f = time.time()
    pos_norm = 0.5 + 0.45 * (1.0 if int(now_f * 2) % 2 == 0 else -1.0) * abs((now_f % 1.0) * 2.0 - 1.0)
    sweep_x = int(20 + max(0.0, min(1.0, (now_f * 0.45) % 1.0)) * (w - 40))
    _ = pos_norm
    draw.ellipse([sweep_x - 10, 146, sweep_x + 10, 166], fill=(34, 211, 238), outline=(224, 242, 254), width=2)

    clean_lbl = (label or "Teste Local 296x240").encode("ascii", errors="ignore").decode("ascii")[:26]
    clock_str = time.strftime("%H:%M:%S")
    draw.text((18, 60), clean_lbl or "Teste Local 296x240", fill=(241, 245, 249))
    draw.text((18, 86), f"HORA LOCAL: {clock_str}", fill=(56, 189, 248))
    draw.text((18, 112), "OLHO MAGICO 296x240 OK", fill=(52, 211, 153))
    draw.text((18, h - 44), "BRIDGE HTTP ATIVA", fill=(148, 163, 184))

    out = io.BytesIO()
    img.save(out, format="JPEG", quality=72, optimize=True)
    return out.getvalue()


def inspect_rtsp_endpoint(ip: str, port: int = 554, timeout: float = 1.5) -> dict[str, Any]:
    """Executa handshake RTSP leve (OPTIONS/DESCRIBE) para diagnosticar 405, 401 ou USER_CMD_SET."""
    info: dict[str, Any] = {
        "reachable": False,
        "status_code": None,
        "has_user_cmd_set": False,
        "requires_auth": False,
        "raw_status": "",
    }
    try:
        with socket.create_connection((ip, int(port)), timeout=timeout) as sock:
            sock.settimeout(timeout)
            info["reachable"] = True
            req = f"OPTIONS rtsp://{ip}:{port}/ RTSP/1.0\r\nCSeq: 1\r\nUser-Agent: Lavf\r\n\r\n".encode("ascii")
            sock.sendall(req)
            resp = sock.recv(1024).decode("latin1", errors="ignore")
            if resp:
                first_line = resp.splitlines()[0].strip()
                info["raw_status"] = first_line
                m = re.search(r"RTSP/\d\.\d\s+(\d{3})", first_line)
                if m:
                    info["status_code"] = int(m.group(1))
                info["has_user_cmd_set"] = "USER_CMD_SET" in resp
                if info["status_code"] == 401 or "www-authenticate" in resp.lower():
                    info["requires_auth"] = True
                elif info["status_code"] == 200:
                    desc = (
                        f"DESCRIBE rtsp://{ip}:{port}/onvif1 RTSP/1.0\r\n"
                        "CSeq: 2\r\nAccept: application/sdp\r\nUser-Agent: Lavf\r\n\r\n"
                    ).encode("ascii")
                    sock.sendall(desc)
                    dresp = sock.recv(1024).decode("latin1", errors="ignore")
                    if "401" in (dresp.splitlines()[0] if dresp else "") or "www-authenticate" in dresp.lower():
                        info["requires_auth"] = True
    except Exception:
        pass
    return info


def list_local_webcams(timeout: float = 4.0) -> list[str]:
    """Lista nomes de webcams DirectShow disponiveis no Windows via ffmpeg."""
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    try:
        proc = subprocess.run(
            ["ffmpeg", "-hide_banner", "-list_devices", "true", "-f", "dshow", "-i", "dummy"],
            capture_output=True,
            timeout=timeout,
            check=False,
            creationflags=creationflags,
        )
        text = (proc.stderr or b"").decode("utf-8", errors="ignore")
    except Exception:
        return []

    devices: list[str] = []
    for line in text.splitlines():
        if "(video)" not in line.lower():
            continue
        m = re.search(r'"([^"]+)"', line)
        if m:
            name = m.group(1).strip()
            if name and name not in devices:
                devices.append(name)
    return devices


def capture_webcam_frame_ffmpeg(device_name: str, timeout: float = 5.0) -> bytes | None:
    """Captura 1 frame JPEG 296x240 de uma webcam DirectShow no Windows."""
    clean_dev = (device_name or "").strip()
    if not clean_dev:
        return None
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    cmd = [
        "ffmpeg",
        "-hide_banner",
        "-loglevel",
        "error",
        "-f",
        "dshow",
        "-i",
        f"video={clean_dev}",
        "-frames:v",
        "1",
        "-vf",
        "scale=296:240:force_original_aspect_ratio=increase,crop=296:240",
        "-q:v",
        "5",
        "-f",
        "image2pipe",
        "-vcodec",
        "mjpeg",
        "-",
    ]
    try:
        proc = subprocess.run(cmd, capture_output=True, timeout=timeout, check=False, creationflags=creationflags)
        if proc.returncode == 0 and _is_valid_jpeg(proc.stdout):
            return proc.stdout
    except Exception:
        return None
    return None


def capture_rtsp_frame_ffmpeg(rtsp_url: str, timeout: float = 6.0, transport: str = "tcp") -> bytes | None:
    """Captura 1 frame JPEG 296x240 a partir de um stream RTSP usando ffmpeg."""
    tr = "udp" if str(transport).lower() == "udp" else "tcp"
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    cmd = [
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
        tr,
        "-i",
        rtsp_url,
        "-frames:v",
        "1",
        "-vf",
        "scale=296:240:force_original_aspect_ratio=increase,crop=296:240",
        "-q:v",
        "5",
        "-f",
        "image2pipe",
        "-vcodec",
        "mjpeg",
        "-",
    ]
    try:
        proc = subprocess.run(cmd, capture_output=True, timeout=timeout, check=False, creationflags=creationflags)
        if proc.returncode == 0 and _is_valid_jpeg(proc.stdout):
            return proc.stdout
    except Exception:
        return None
    return None


def _try_http_jpeg(url: str, username: str, password: str, timeout: float = 2.0) -> bytes | None:
    auths: list[Any] = [None]
    if username:
        auths = [HTTPBasicAuth(username, password), HTTPDigestAuth(username, password)]
    for auth in auths:
        try:
            resp = requests.get(url, auth=auth, timeout=timeout, stream=False)
            if resp.status_code == 200 and _is_valid_jpeg(resp.content):
                return resp.content
        except Exception:
            continue
    return None


def probe_camera_protocol(
    ip: str,
    username: str = "",
    password: str = "",
    port_http: int = 80,
    port_rtsp: int = 554,
    custom_url: str = "",
) -> dict[str, Any]:
    """Assistente Testar Protocolo: identifica HTTP JPEG, RTSP (TCP/UDP), Teste Local ou Webcam."""
    logger = get_logger()
    clean_ip = (ip or "").strip()
    clean_custom = (custom_url or "").strip()

    if clean_custom:
        low = clean_custom.lower()
        if low == "test://pattern":
            jpg = render_test_pattern_jpeg("Teste Local 296x240")
            return {
                "ok": True,
                "mode": "PC_BRIDGE_TEST",
                "resolved_url": "test://pattern",
                "snapshot_bytes": jpg,
                "summary": "Camera de Teste Local 296x240 validada (Bridge).",
            }
        if low.startswith("webcam://"):
            dev_name = clean_custom[len("webcam://"):].strip()
            jpg = capture_webcam_frame_ffmpeg(dev_name)
            if jpg:
                return {
                    "ok": True,
                    "mode": "PC_BRIDGE_WEBCAM",
                    "resolved_url": clean_custom,
                    "snapshot_bytes": jpg,
                    "summary": f"Webcam '{dev_name}' validada via Bridge ffmpeg.",
                }
            return {
                "ok": False,
                "mode": "UNSUPPORTED",
                "error_code": "WEBCAM_FAIL",
                "resolved_url": "",
                "snapshot_bytes": b"",
                "summary": f"Nao foi possivel capturar quadro da webcam '{dev_name}'.",
            }
        if low.startswith("http://") or low.startswith("https://"):
            jpg = _try_http_jpeg(clean_custom, username, password)
            if jpg:
                return {
                    "ok": True,
                    "mode": "ESP32_DIRECT_JPEG",
                    "resolved_url": clean_custom,
                    "snapshot_bytes": jpg,
                    "summary": "HTTP JPEG direto validado (leitura nativa no ESP32-S3).",
                }
        elif low.startswith("rtsp://"):
            full_rtsp = _inject_url_credentials(clean_custom, username, password) if "@" not in clean_custom else clean_custom
            for tr in ("tcp", "udp"):
                jpg = capture_rtsp_frame_ffmpeg(full_rtsp, timeout=5.5, transport=tr)
                if jpg:
                    return {
                        "ok": True,
                        "mode": "PC_BRIDGE_RTSP",
                        "resolved_url": full_rtsp,
                        "rtsp_transport": tr,
                        "snapshot_bytes": jpg,
                        "summary": f"Stream RTSP validado ({tr.upper()}) via Bridge ffmpeg.",
                    }
        return {
            "ok": False,
            "mode": "UNSUPPORTED",
            "error_code": "INVALID_CUSTOM_URL",
            "resolved_url": "",
            "snapshot_bytes": b"",
            "summary": "A URL informada nao retornou JPEG nem stream RTSP valido.",
        }

    if not clean_ip:
        return {
            "ok": False,
            "mode": "UNSUPPORTED",
            "error_code": "MISSING_IP",
            "resolved_url": "",
            "snapshot_bytes": b"",
            "summary": "Informe o IP da camera ou selecione uma da busca.",
        }

    # 1. Tenta caminhos HTTP Snapshot diretos (ideais para leitura direta do ESP32-S3)
    for path in HTTP_SNAPSHOT_CANDIDATES:
        url = f"http://{clean_ip}:{port_http}{path}" if port_http != 80 else f"http://{clean_ip}{path}"
        jpg = _try_http_jpeg(url, username, password)
        if jpg:
            logger.info("camera_discovery", "probe", "Protocolo HTTP JPEG direto detectado", meta={"ip": clean_ip, "path": path})
            return {
                "ok": True,
                "mode": "ESP32_DIRECT_JPEG",
                "resolved_url": url,
                "snapshot_bytes": jpg,
                "summary": f"Snapshot HTTP JPEG direto encontrado em {path}.",
            }

    # 2. Diagnostico rapido na porta RTSP antes de testar rotas
    rtsp_info = inspect_rtsp_endpoint(clean_ip, port_rtsp)
    if rtsp_info["reachable"] and rtsp_info["status_code"] == 405:
        if rtsp_info["has_user_cmd_set"]:
            summary = (
                "Camera rejeitou RTSP (405 Method Not Allowed - perfil Yoosee/Trolink). "
                "Ative RTSP/NVR no app da camera, defina a senha local e preencha Usuario (admin) e Senha."
            )
        else:
            summary = "Camera rejeitou RTSP (405 Method Not Allowed). Verifique se o RTSP esta ativado no app."
        logger.warning("camera_discovery", "probe", "RTSP rejeitado com 405", meta={"ip": clean_ip})
        return {
            "ok": False,
            "mode": "UNSUPPORTED",
            "error_code": "RTSP_405",
            "resolved_url": "",
            "snapshot_bytes": b"",
            "summary": summary,
        }

    if rtsp_info["reachable"] and rtsp_info["requires_auth"] and not username and not password:
        logger.warning("camera_discovery", "probe", "RTSP exigiu autenticacao (401)", meta={"ip": clean_ip})
        return {
            "ok": False,
            "mode": "UNSUPPORTED",
            "error_code": "RTSP_401",
            "resolved_url": "",
            "snapshot_bytes": b"",
            "summary": "Camera exigiu autenticacao RTSP (401). Preencha Usuario (ex: admin) e Senha local.",
        }

    # 3. Fallback: testa rotas RTSP com ffmpeg (TCP primeiro, depois UDP nos caminhos principais)
    if rtsp_info["reachable"]:
        attempts: list[tuple[str, str]] = [(path, "tcp") for path in RTSP_STREAM_CANDIDATES]
        attempts.extend((path, "udp") for path in RTSP_UDP_FALLBACK_CANDIDATES)
        for path, tr in attempts:
            base_rtsp = f"rtsp://{clean_ip}:{port_rtsp}{path}"
            full_rtsp = _inject_url_credentials(base_rtsp, username, password)
            jpg = capture_rtsp_frame_ffmpeg(full_rtsp, timeout=5.5, transport=tr)
            if jpg:
                logger.info(
                    "camera_discovery",
                    "probe",
                    "Protocolo RTSP detectado para Bridge",
                    meta={"ip": clean_ip, "path": path, "transport": tr},
                )
                return {
                    "ok": True,
                    "mode": "PC_BRIDGE_RTSP",
                    "resolved_url": full_rtsp,
                    "rtsp_transport": tr,
                    "snapshot_bytes": jpg,
                    "summary": f"Stream RTSP ({tr.upper()}) validado em {path} (convertido para 296x240 pela Bancada).",
                }

    logger.warning("camera_discovery", "probe", "Nenhum endpoint compativel respondeu", meta={"ip": clean_ip})
    return {
        "ok": False,
        "mode": "UNSUPPORTED",
        "error_code": "CAM_UNREACHABLE" if not rtsp_info["reachable"] else "RTSP_NO_STREAM",
        "resolved_url": "",
        "snapshot_bytes": b"",
        "summary": "Nao foi possivel validar HTTP JPEG ou RTSP. Verifique IP, porta, usuario e senha.",
    }
