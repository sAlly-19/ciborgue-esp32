from __future__ import annotations

import hashlib
import hmac
import json
import socket
import threading
import time
import uuid
from collections import deque
from typing import Any, Callable

from app.logging_service import get_logger

MESH_UDP_PORT = 4211
DISCOVER_UDP_PORT = 4210
MAX_DIALOG_TURNS = 4
DIALOG_COOLDOWN_S = 60.0
PEER_TTL_S = 35.0


def _canonical_sig_bytes(payload: dict[str, Any]) -> bytes:
    body_parts = []
    for field in ("message", "emotion", "kind", "mode", "topic", "choice"):
        val = payload.get(field)
        if val not in (None, ""):
            body_parts.append(str(val))
    body = "|".join(body_parts)
    canonical = "|".join([
        str(payload.get("type") or ""),
        str(payload.get("msg_id") or ""),
        str(payload.get("from") or ""),
        str(payload.get("to") or ""),
        body,
    ])
    return canonical.encode("utf-8")


def compute_mesh_sig(payload_without_sig: dict[str, Any], mesh_key: str) -> str:
    """Calcula assinatura HMAC-SHA256 truncada (16 hex) alinhada byte-a-byte com o ESP32-S3."""
    key = (mesh_key or "").strip()
    if not key:
        return ""
    digest = hmac.new(key.encode("utf-8"), _canonical_sig_bytes(payload_without_sig), hashlib.sha256).hexdigest()
    return digest[:16]


def sign_mesh_packet(packet: dict[str, Any], mesh_key: str) -> dict[str, Any]:
    out = dict(packet)
    sig = compute_mesh_sig(out, mesh_key)
    if sig:
        out["sig"] = sig
    else:
        out.pop("sig", None)
    return out


def verify_mesh_packet(packet: dict[str, Any], mesh_key: str) -> bool:
    """Valida pacote Multi-Ciborgue conforme a mesh_key configurada."""
    key = (mesh_key or "").strip()
    if not key:
        return True
    provided = str(packet.get("sig", "") or "").strip().lower()
    if not provided:
        return False
    expected = compute_mesh_sig(packet, key).lower()
    return hmac.compare_digest(provided, expected)


class MeshNetworkManager:
    """Gerencia descoberta LAN (UDP 4211), no virtual local e as 5 interacoes Multi-Ciborgue."""

    def __init__(
        self,
        local_id: str = "bancada-pc",
        local_name: str = "Bancada-PC",
        mesh_key: str = "",
        on_peers_changed: Callable[[list[dict[str, Any]]], None] | None = None,
        on_intercom: Callable[[dict[str, Any]], None] | None = None,
        on_event_log: Callable[[str], None] | None = None,
        on_send_esp_api: Callable[[str, dict[str, Any]], Any] | None = None,
    ):
        self.local_id = local_id
        self.local_name = local_name
        self.mesh_key = (mesh_key or "").strip()
        self.on_peers_changed = on_peers_changed
        self.on_intercom = on_intercom
        self.on_event_log = on_event_log
        self.on_send_esp_api = on_send_esp_api

        self.logger = get_logger()
        self._lock = threading.Lock()
        self._peers: dict[str, dict[str, Any]] = {}
        self._seen_ids: deque[str] = deque(maxlen=64)
        self._virtual_enabled = False
        self._virtual_name = "Ciborgue-Virtual"
        self._last_dialog_ts = 0.0
        self._dialog_turns_used = 0
        self._running = False
        self._sock: socket.socket | None = None
        self._thread: threading.Thread | None = None

    def set_mesh_key(self, mesh_key: str):
        with self._lock:
            self.mesh_key = (mesh_key or "").strip()
        self.logger.info("mesh", "set_mesh_key", "Chave LAN atualizada no gerenciador Multi-Ciborgue")

    def enable_virtual_peer(self, enabled: bool, name: str = "Ciborgue-Virtual"):
        with self._lock:
            self._virtual_enabled = bool(enabled)
            self._virtual_name = (name or "Ciborgue-Virtual").strip()
            if self._virtual_enabled:
                self._peers["virtual-peer-01"] = {
                    "id": "virtual-peer-01",
                    "name": self._virtual_name,
                    "room": "Bancada Virtual",
                    "ip": "127.0.0.1",
                    "state": "IDLE",
                    "emotion": "HAPPY",
                    "rssi": -35,
                    "virtual": True,
                    "last_seen": time.time(),
                }
            else:
                self._peers.pop("virtual-peer-01", None)
        self.logger.info("mesh", "virtual_peer", f"No virtual {'ativado' if enabled else 'desativado'}")
        self._notify_peers()

    def is_virtual_enabled(self) -> bool:
        return self._virtual_enabled

    def start(self):
        if self._running:
            return
        self._running = True
        self._thread = threading.Thread(target=self._listen_loop, daemon=True)
        self._thread.start()

    def stop(self):
        self._running = False
        if self._sock:
            try:
                self._sock.close()
            except Exception:
                pass
            self._sock = None

    def get_peers(self) -> list[dict[str, Any]]:
        now = time.time()
        with self._lock:
            expired = [
                pid
                for pid, info in self._peers.items()
                if not info.get("virtual") and (now - float(info.get("last_seen", 0))) > PEER_TTL_S
            ]
            for pid in expired:
                self._peers.pop(pid, None)
            return [dict(v) for v in self._peers.values()]

    def _notify_peers(self):
        if self.on_peers_changed:
            try:
                self.on_peers_changed(self.get_peers())
            except Exception:
                pass

    def _emit_log(self, msg: str):
        if self.on_event_log:
            try:
                self.on_event_log(msg)
            except Exception:
                pass

    def _broadcast_targets(self) -> list[str]:
        targets = ["255.255.255.255"]
        try:
            local_ip = socket.gethostbyname(socket.gethostname())
            parts = local_ip.split(".")
            if len(parts) == 4:
                bcast = f"{parts[0]}.{parts[1]}.{parts[2]}.255"
                if bcast not in targets:
                    targets.insert(0, bcast)
        except Exception:
            pass
        return targets

    def _send_udp(self, packet: dict[str, Any], target_ip: str | None = None, port: int = MESH_UDP_PORT):
        signed = sign_mesh_packet(packet, self.mesh_key)
        raw = json.dumps(signed, ensure_ascii=False).encode("utf-8")
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            sock.settimeout(0.5)
            dests = [target_ip] if target_ip else self._broadcast_targets()
            for dest in dests:
                if not dest or dest == "127.0.0.1":
                    continue
                try:
                    sock.sendto(raw, (dest, port))
                except Exception:
                    continue
        finally:
            sock.close()

    def _listen_loop(self):
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            sock.bind(("", MESH_UDP_PORT))
            sock.settimeout(0.6)
            self._sock = sock
        except Exception as exc:
            self.logger.warning("mesh", "bind_udp", f"Nao foi possivel escutar UDP {MESH_UDP_PORT}: {exc}")
            return

        while self._running:
            try:
                data, addr = sock.recvfrom(2048)
                txt = data.decode("utf-8", errors="ignore").strip()
                if not txt.startswith("{"):
                    continue
                pkt = json.loads(txt)
                if isinstance(pkt, dict):
                    self.handle_incoming_packet(pkt, sender_ip=addr[0])
            except socket.timeout:
                continue
            except OSError:
                break
            except Exception as exc:
                self.logger.debug("mesh", "recv", f"Pacote mesh ignorado: {exc}")

    def handle_incoming_packet(self, pkt: dict[str, Any], sender_ip: str = ""):
        """Processa pacotes UDP Mesh com deduplicacao anti-loop e validacao HMAC."""
        src = str(pkt.get("from", "") or "").strip()
        if not src or src == self.local_id:
            return
        if not verify_mesh_packet(pkt, self.mesh_key):
            self.logger.warning("mesh", "verify_sig", "Pacote Mesh rejeitado por falha na chave LAN", meta={"from": src})
            return

        msg_id = str(pkt.get("msg_id", "") or "").strip()
        with self._lock:
            if msg_id and msg_id in self._seen_ids:
                return
            if msg_id:
                self._seen_ids.append(msg_id)

        ptype = str(pkt.get("type", "") or "").upper()
        if ptype == "HELLO":
            peer_ip = str(pkt.get("ip", "") or sender_ip).strip()
            with self._lock:
                self._peers[src] = {
                    "id": src,
                    "name": str(pkt.get("name", src)),
                    "room": str(pkt.get("room", "LAN")),
                    "ip": peer_ip,
                    "state": str(pkt.get("state", "IDLE")),
                    "emotion": str(pkt.get("emotion", "NEUTRAL")),
                    "rssi": int(pkt.get("rssi", 0) or 0),
                    "virtual": False,
                    "last_seen": time.time(),
                }
            self._notify_peers()
        elif ptype == "INTERCOM":
            payload = {
                "from": str(pkt.get("from_name", src)),
                "message": str(pkt.get("message", "")),
                "ts": time.strftime("%H:%M:%S"),
            }
            if self.on_intercom:
                self.on_intercom(payload)
            self._emit_log(f"Recado de {payload['from']}: {payload['message']}")

    def _new_packet(self, ptype: str, target_id: str = "*", **extra: Any) -> dict[str, Any]:
        pkt = {
            "v": 1,
            "type": ptype,
            "msg_id": uuid.uuid4().hex[:10],
            "from": self.local_id,
            "from_name": self.local_name,
            "to": target_id or "*",
            "hops": 1,
        }
        pkt.update(extra)
        return pkt

    def _forward_to_esp(self, action: str, payload: dict[str, Any]) -> bool:
        if self.on_send_esp_api:
            body = {"action": action, **payload}
            try:
                res = self.on_send_esp_api("/api/mesh", body)
                return res is not False
            except Exception as exc:
                self.logger.debug("mesh", "forward_esp", f"Falha ao encaminhar {action} ao ESP32: {exc}")
        return False

    def discover_peers(self) -> list[dict[str, Any]]:
        pkt = self._new_packet("HELLO", "*", ip="", state="IDLE", emotion="NEUTRAL")
        self._send_udp(pkt, port=MESH_UDP_PORT)
        self._forward_to_esp("discover", {"msg_id": pkt["msg_id"]})
        self.logger.info("mesh", "discover", "Varredura Multi-Ciborgue disparada na LAN")
        return self.get_peers()

    def send_emotion_pulse(self, emotion: str, target_id: str = "*"):
        emo = (emotion or "HAPPY").strip().upper()
        pkt = self._new_packet("EMOTION_CHAIN", target_id, emotion=emo)
        self._send_udp(pkt)
        self._forward_to_esp("emotion", {"target": target_id, "emotion": emo, "msg_id": pkt["msg_id"]})
        if self._virtual_enabled and target_id in ("*", "virtual-peer-01"):
            with self._lock:
                if "virtual-peer-01" in self._peers:
                    self._peers["virtual-peer-01"]["emotion"] = emo
            self._notify_peers()
            self._emit_log(f"[No Virtual] Reagiu em cadeia com expressao {emo}.")
        self.logger.info("mesh", "emotion_pulse", "Contagio emocional enviado", meta={"target": target_id, "emotion": emo})

    def send_intercom(self, message: str, target_id: str = "*"):
        msg = (message or "").strip()
        if not msg:
            return
        pkt = self._new_packet("INTERCOM", target_id, message=msg[:160])
        self._send_udp(pkt)
        self._forward_to_esp("intercom", {"target": target_id, "message": msg[:160], "msg_id": pkt["msg_id"]})
        if self._virtual_enabled and target_id in ("*", "virtual-peer-01"):
            self._emit_log(f"[No Virtual] Recado recebido na tela 296x240: '{msg[:160]}'")
        self.logger.info("mesh", "intercom", "Recado enviado na rede", meta={"target": target_id})

    def send_squad_sync(self, kind: str, data: dict[str, Any] | None = None, target_id: str = "*"):
        payload = data or {}
        pkt = self._new_packet("SQUAD_SYNC", target_id, kind=kind, data=payload)
        self._send_udp(pkt)
        self._forward_to_esp("squad_sync", {"target": target_id, "kind": kind, "msg_id": pkt["msg_id"], **payload})
        if self._virtual_enabled and target_id in ("*", "virtual-peer-01"):
            self._emit_log(f"[No Virtual] Rotina em Squad sincronizada: {kind}")
        self.logger.info("mesh", "squad_sync", f"Rotina sincronizada enviada: {kind}", meta={"target": target_id})

    def start_dialog(self, topic: str, target_id: str = "*", max_turns: int = MAX_DIALOG_TURNS) -> tuple[bool, str]:
        now = time.time()
        elapsed = now - self._last_dialog_ts
        if self._last_dialog_ts > 0 and elapsed < DIALOG_COOLDOWN_S:
            wait_s = int(DIALOG_COOLDOWN_S - elapsed)
            return False, f"Aguarde {wait_s}s (cooldown entre dialogos para economizar API)."

        clean_topic = (topic or "como esta o dia hoje").strip()[:120]
        capped_turns = max(1, min(MAX_DIALOG_TURNS, int(max_turns)))
        self._last_dialog_ts = now
        self._dialog_turns_used = capped_turns

        pkt = self._new_packet("DIALOG_TURN", target_id, turn=1, max_turns=capped_turns, topic=clean_topic)
        # Se houver ESP32 conectado, delegar exclusivamente via /api/mesh para evitar que o UDP
        # da bancada (from="bancada-pc") chegue antes e mate o Turno 2 no ESP32 receptor.
        forwarded = self._forward_to_esp(
            "dialog",
            {"target": target_id, "topic": clean_topic, "max_turns": capped_turns, "msg_id": pkt["msg_id"]},
        )
        if not forwarded:
            self._send_udp(pkt)
        if self._virtual_enabled:
            self._emit_log(f"[No Virtual] Dialogo iniciado sobre '{clean_topic}' (limite {capped_turns} turnos).")
        self.logger.info("mesh", "start_dialog", "Dialogo Multi-Ciborgue iniciado", meta={"turns": capped_turns})
        return True, f"Dialogo iniciado (limite {capped_turns} turnos)."

    def send_choreo(self, mode: str, target_id: str = "*"):
        import random
        clean_mode = (mode or "wave_rgb").strip().lower()
        extra: dict[str, Any] = {"mode": clean_mode, "delay_ms": 180}
        if clean_mode == "rps_game":
            extra["choice"] = random.choice(["Pedra", "Papel", "Tesoura"])
        pkt = self._new_packet("CHOREO", target_id, **extra)
        self._send_udp(pkt)
        esp_payload = {"target": target_id, "mode": clean_mode, "msg_id": pkt["msg_id"]}
        if "choice" in extra:
            esp_payload["choice"] = extra["choice"]
        self._forward_to_esp("choreo", esp_payload)
        if self._virtual_enabled:
            self._emit_log(f"[No Virtual] Coreografia/jogo executado: {clean_mode}.")
        self.logger.info("mesh", "choreo", f"Coreografia disparada: {clean_mode}", meta={"target": target_id})
