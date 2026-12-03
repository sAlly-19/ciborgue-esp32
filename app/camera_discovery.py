from __future__ import annotations

import ipaddress
import re
import socket
import subprocess
import uuid
import xml.etree.ElementTree as ET
from concurrent.futures import ThreadPoolExecutor, as_completed
from typing import Any
from urllib.parse import urlparse, urlunparse

import requests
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
    "/stream1",
    "/stream2",
    "/h264Preview_01_sub",
    "/h264Preview_01_main",
    "/cam/realmonitor?channel=1&subtype=1",
    "/live/ch00_1",
    "/",
)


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


def capture_rtsp_frame_ffmpeg(rtsp_url: str, timeout: float = 5.0) -> bytes | None:
    """Captura 1 frame JPEG 296x240 a partir de um stream RTSP usando ffmpeg gratuito instalado no sistema."""
    cmd = [
        "ffmpeg",
        "-hide_banner",
        "-loglevel",
        "error",
        "-rtsp_transport",
        "tcp",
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
        proc = subprocess.run(cmd, capture_output=True, timeout=timeout, check=False)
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
    """Assistente Testar Protocolo: identifica automaticamente HTTP JPEG direto ou RTSP via Bridge ffmpeg."""
    logger = get_logger()
    clean_ip = (ip or "").strip()
    clean_custom = (custom_url or "").strip()

    if clean_custom:
        low = clean_custom.lower()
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
            jpg = capture_rtsp_frame_ffmpeg(full_rtsp)
            if jpg:
                return {
                    "ok": True,
                    "mode": "PC_BRIDGE_RTSP",
                    "resolved_url": full_rtsp,
                    "snapshot_bytes": jpg,
                    "summary": "Stream RTSP validado via Bridge ffmpeg da Bancada.",
                }
        return {
            "ok": False,
            "mode": "UNSUPPORTED",
            "resolved_url": "",
            "snapshot_bytes": b"",
            "summary": "A URL informada nao retornou JPEG nem stream RTSP valido.",
        }

    if not clean_ip:
        return {
            "ok": False,
            "mode": "UNSUPPORTED",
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

    # 2. Fallback: testa rotas RTSP com ffmpeg para Bridge da Bancada
    for path in RTSP_STREAM_CANDIDATES:
        base_rtsp = f"rtsp://{clean_ip}:{port_rtsp}{path}"
        full_rtsp = _inject_url_credentials(base_rtsp, username, password)
        jpg = capture_rtsp_frame_ffmpeg(full_rtsp)
        if jpg:
            logger.info("camera_discovery", "probe", "Protocolo RTSP detectado para Bridge", meta={"ip": clean_ip, "path": path})
            return {
                "ok": True,
                "mode": "PC_BRIDGE_RTSP",
                "resolved_url": full_rtsp,
                "snapshot_bytes": jpg,
                "summary": f"Stream RTSP validado em {path} (sera convertido para 296x240 pela Bancada).",
            }

    logger.warning("camera_discovery", "probe", "Nenhum endpoint compativel respondeu", meta={"ip": clean_ip})
    return {
        "ok": False,
        "mode": "UNSUPPORTED",
        "resolved_url": "",
        "snapshot_bytes": b"",
        "summary": "Nao foi possivel validar HTTP JPEG ou RTSP. Verifique IP, porta, usuario e senha.",
    }
