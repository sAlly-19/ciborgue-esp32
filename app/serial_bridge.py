import os
import html
import json
import time
import socket
import threading
import requests
import serial
import serial.tools.list_ports

from app.config import PROJECT_ROOT
from app.lan_tls import PinnedLanSession, is_sha256_fingerprint
from app.secure_store import SecureLocalStore
from app.signals import BridgeSignals


MIRROR_JSON_PATH = PROJECT_ROOT / "ciborgue_memory_mirror.json"


def find_esp32_serial_port(preferred: str = "AUTO") -> str | None:
    """
    Localiza a porta USB Serial física do ESP32-S3 se estiver conectada no PC.
    Retorna None caso o ESP32 esteja desconectado do USB (ex.: ligado na tomada/carregador).
    """
    ports = list(serial.tools.list_ports.comports())
    if not ports:
        return None

    if preferred and preferred.upper() != "AUTO":
        for p in ports:
            if p.device.upper() == preferred.upper():
                return p.device

    usb_vids = {0x303A, 0x1A86, 0x10C4, 0x0403}
    for p in ports:
        desc = f"{p.description} {p.manufacturer or ''} {p.hwid}".lower()
        if "bluetooth" in desc or "bthmodem" in desc:
            continue
        if getattr(p, "vid", None) in usb_vids or any(
            k in desc for k in ["ch343", "ch340", "cp210", "espressif", "usb-enhanced-serial", "jtag", "usb serial"]
        ):
            return p.device
    return None


def discover_all_esp32_wifi(timeout: float = 1.2) -> list[dict]:
    """Descobre todos os Ciborgues ESP32-S3 ativos na sub-rede Wi-Fi via Broadcast UDP 4210."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.settimeout(timeout)

    targets = ["255.255.255.255"]
    try:
        local_ip = socket.gethostbyname(socket.gethostname())
        parts = local_ip.split(".")
        if len(parts) == 4:
            targets.insert(0, f"{parts[0]}.{parts[1]}.{parts[2]}.255")
    except Exception:
        pass

    found: dict[str, dict] = {}
    for addr in targets:
        try:
            sock.sendto(b"CIBORGUE_DISCOVER", (addr, 4210))
        except Exception:
            continue

    end_at = time.monotonic() + timeout
    while time.monotonic() < end_at:
        remaining = max(0.05, end_at - time.monotonic())
        sock.settimeout(remaining)
        try:
            data, sender = sock.recvfrom(1024)
            txt = data.decode("utf-8", errors="ignore").strip()
            if "Ciborgue" in txt or "ip" in txt:
                info = {"ip": sender[0], "port": 80, "device": "Ciborgue ESP32-S3"}
                if txt.startswith("{"):
                    try:
                        parsed = json.loads(txt)
                        if isinstance(parsed, dict):
                            info.update(parsed)
                            info["ip"] = sender[0]
                    except Exception:
                        pass
                found[info["ip"]] = info
        except socket.timeout:
            break
        except Exception:
            break
    sock.close()
    return list(found.values())


def discover_esp32_wifi_ip(timeout: float = 1.2) -> str | None:
    """
    Descobre automaticamente o IP do ESP32-S3 na rede Wi-Fi via Broadcast UDP na porta 4210
    (mesmo protocolo usado pelo App Android).
    """
    peers = discover_all_esp32_wifi(timeout=timeout)
    return peers[0]["ip"] if peers else None


class SerialBridgeManager:
    """
    Ponte Híbrida Inteligente (USB Serial + Wi-Fi Automático):
    - Se o ESP32-S3 estiver no cabo USB (ex: COM4), comunica via Serial a 115200 bps.
    - Se o ESP32-S3 estiver ligado apenas na tomada/carregador, descobre automaticamente o IP
      dele na rede Wi-Fi (UDP 4210) e sincroniza tudo (Voz, Rosto 296x240, Telemetria, Tarefas,
      Memórias e Comandos) via HTTP REST sem precisar de cabo USB!
    """
    def __init__(self, signals: BridgeSignals):
        self.signals = signals
        self.ser = None
        self.wifi_ip = None
        self.device_wifi_ip: str | None = None
        self.secure_store = SecureLocalStore()
        self.http_session = requests.Session()
        self.http_lock = threading.Lock()
        self._logged_401 = False
        self.device_token = ""
        saved_token = self.secure_store.get_device_token() or os.getenv("CIBORGUE_DEVICE_TOKEN", "").strip()
        self.lan_fingerprint, lan_token = self.secure_store.get_lan_pairing()
        if is_sha256_fingerprint(self.lan_fingerprint) and lan_token:
            self.http_session = PinnedLanSession(self.lan_fingerprint, lan_token)
            self.device_token = lan_token
        else:
            self.lan_fingerprint = ""
            if saved_token:
                self.set_device_token(saved_token, persist=False)
        self.lock = threading.Lock()
        self.lipsync_lock = threading.Lock()
        self.latest_lipsync = None
        self.running = True
        self.provisioned_once = False
        self.last_wifi_reply = None
        self.last_sync_tasks_ts = 0.0
        self.mirror_state = {"memories": [], "tasks": []}
        self._load_local_mirror()

    def _load_local_mirror(self):
        try:
            if MIRROR_JSON_PATH.exists():
                self.mirror_state = json.loads(MIRROR_JSON_PATH.read_text(encoding="utf-8"))
        except Exception:
            pass

    def _save_local_mirror(self):
        try:
            tmp = MIRROR_JSON_PATH.with_suffix(".tmp")
            tmp.write_text(
                json.dumps(self.mirror_state, ensure_ascii=False, indent=2),
                encoding="utf-8"
            )
            os.replace(tmp, MIRROR_JSON_PATH)
        except Exception:
            pass

    def start(self):
        threading.Thread(target=self._worker_loop, daemon=True).start()

    def stop(self):
        self.running = False
        with self.lock:
            if self.ser and self.ser.is_open:
                try:
                    self.ser.close()
                except Exception:
                    pass

    def queue_lipsync(self, amp: float, zcr: float):
        # Runs on the audio thread. Keep only the most recent sample.
        with self.lipsync_lock:
            self.latest_lipsync = (time.monotonic(), amp, zcr)

    def _send_latest_lipsync(self):
        with self.lipsync_lock:
            sample, self.latest_lipsync = self.latest_lipsync, None
        if sample is None or time.monotonic() - sample[0] > 0.10:
            return
        _, amp, zcr = sample
        with self.lock:
            if self.ser and self.ser.is_open:
                self.ser.write(f"CMD:LIPSYNC={amp:.3f},{zcr:.3f}\n".encode("ascii"))

    def send_cmd(self, cmd: str):
        cmd = cmd.strip()
        if not cmd:
            return

        # 1. Se conectado via Cabo USB Serial
        with self.lock:
            if self.ser and self.ser.is_open:
                try:
                    self.ser.write((cmd + "\n").encode("utf-8"))
                    return
                except Exception as e:
                    self.signals.log_message.emit(f"[Serial] Erro ao enviar comando: {e}")

        # 2. Se conectado sem fio via Wi-Fi (ESP32 ligado na tomada/carregador)
        if self.wifi_ip:
            threading.Thread(target=self._send_wifi_cmd_async, args=(self.wifi_ip, cmd), daemon=True).start()

    def _find_authenticated_peer(self, peers):
        for peer in peers:
            if (peer.get("scheme") == "https") != bool(self.lan_fingerprint):
                continue
            ip = peer["ip"]
            try:
                with self.http_lock:
                    response = self.http_session.get(
                        f"{self._api_base(ip)}/api/status", timeout=2.5
                    )
                if response.status_code == 200:
                    status = response.json()
                    if isinstance(status, dict) and status.get("ok") is True:
                        return ip, status
            except (requests.RequestException, ValueError):
                continue
        return None

    def _api_base(self, ip: str) -> str:
        scheme = "https" if self.lan_fingerprint else "http"
        return f"{scheme}://{ip}"

    def post_api(self, path: str, payload: dict, target_ip: str | None = None, timeout: float = 4.0) -> dict | None:
        """Envia requisicao POST JSON para o endpoint HTTP do ESP32 ativo ou alvo informado."""
        ip = (target_ip or self.wifi_ip or self.device_wifi_ip or "").strip()
        if not ip:
            return None
        clean_path = path if path.startswith("/") else f"/{path}"
        try:
            with self.http_lock:
                r = self.http_session.post(f"{self._api_base(ip)}{clean_path}", json=payload, timeout=timeout)
            if r.status_code == 200:
                return r.json()
        except Exception as e:
            self.signals.log_message.emit(f"[Wi-Fi] Falha em {clean_path} ({ip}): {e}")
        return None

    def set_device_token(self, token: str, persist: bool = True):
        clean = (token or "").strip()
        if not clean or self.lan_fingerprint:
            return
        self.device_token = clean
        self._logged_401 = False
        with self.http_lock:
            self.http_session.headers["Authorization"] = f"Bearer {clean}"
        if persist:
            try:
                self.secure_store.set_device_token(clean)
            except Exception:
                pass

    def _poll_chat_job(self, base_url: str, job_id: str, timeout_s: float = 16.0) -> dict | None:
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline and self.running:
            with self.http_lock:
                r = self.http_session.get(
                    f"{base_url}/api/chat/result",
                    params={"id": job_id},
                    timeout=3.0,
                )
            if r.status_code != 200:
                return None
            data = r.json()
            status = str(data.get("status", "")).lower()
            if status in ("done", "error"):
                return data
            time.sleep(0.25)
        return None

    def _send_wifi_cmd_async(self, ip: str, cmd: str):
        base_url = self._api_base(ip)
        try:
            if cmd.startswith("MIC:"):
                pergunta = cmd[4:].strip()
                if not pergunta:
                    return
                self.signals.state_changed.emit("THINK")
                with self.http_lock:
                    r = self.http_session.post(
                        f"{base_url}/api/chat",
                        json={"message": pergunta},
                        timeout=6
                    )
                data = None
                if r.status_code == 202:
                    job_id = str(r.json().get("job_id", "")).strip()
                    if job_id:
                        data = self._poll_chat_job(base_url, job_id)
                elif r.status_code == 200:
                    data = r.json()
                if isinstance(data, dict) and data.get("status") != "error":
                    reply = str(data.get("reply", "")).strip()
                    emo = str(data.get("emotion", "")).strip()
                    if emo:
                        self.signals.emotion_changed.emit(emo)
                    if reply and reply != self.last_wifi_reply:
                        self.last_wifi_reply = reply
                        self.signals.say_requested.emit(reply, "device")
                    self._sync_wifi_tasks_and_memories(ip)
                else:
                    self.signals.state_changed.emit("IDLE")
                    err_msg = data.get("error", f"HTTP {r.status_code}") if isinstance(data, dict) else f"HTTP {r.status_code}"
                    self.signals.log_message.emit(f"[Wi-Fi] Falha no chat: {err_msg}")
            elif cmd.startswith("CMD:TFT_BRI="):
                brightness = int(cmd.split("=", 1)[1])
                r = self.http_session.post(
                    f"{base_url}/api/config", json={"tft_brightness": brightness}, timeout=5
                )
                r.raise_for_status()
                self._apply_wifi_status_dict(r.json(), speak_on_new_reply=False)
            else:
                r = self.http_session.post(
                    f"{base_url}/api/command",
                    json={"cmd": cmd},
                    timeout=5
                )
                if r.status_code == 200:
                    self._apply_wifi_status_dict(r.json(), speak_on_new_reply=(cmd == "CMD:PET"))
                    if (
                        cmd.startswith("CMD:TASK_")
                        or cmd.startswith("CMD:MEM_")
                        or cmd.startswith("CMD:ALARM_")
                        or cmd in ("CMD:PET", "CMD:MOOD_CARD")
                        or cmd.startswith("CMD:DESK_CLOCK=")
                    ):
                        self._sync_wifi_tasks_and_memories(ip)
        except Exception as e:
            self.signals.log_message.emit(f"[Wi-Fi] Aviso ({ip}): {e}")

    def provision_nvs(self, ssid: str, pw: str, key: str, city: str):
        if self.ser and self.ser.is_open:
            if key and key != "sua_chave_gemini_aqui":
                self.send_cmd(f"CFG:KEY={key}")
                time.sleep(0.12)
            if city:
                self.send_cmd(f"CFG:CITY={city}")
                time.sleep(0.12)
            if ssid and ssid != "seu_wifi_2.4ghz_aqui":
                self.send_cmd(f"CFG:WIFI={ssid}|{pw}")
        elif self.wifi_ip:
            def _post_cfg():
                try:
                    self.http_session.post(
                        f"{self._api_base(self.wifi_ip)}/api/config",
                        json={
                            "wifi_ssid": ssid,
                            "wifi_password": pw,
                            "gemini_key": key,
                            "city": city
                        },
                        timeout=6
                    )
                except Exception:
                    pass
            threading.Thread(target=_post_cfg, daemon=True).start()

    def _sync_wifi_tasks_and_memories(self, ip: str):
        try:
            rt = self.http_session.get(f"{self._api_base(ip)}/api/tasks", timeout=3)
            if rt.status_code == 200:
                tasks = rt.json()
                if isinstance(tasks, list):
                    self.mirror_state["tasks"] = tasks
                    self._save_local_mirror()
                    self.signals.tasks_updated.emit(tasks)

            rm = self.http_session.get(f"{self._api_base(ip)}/api/memories", timeout=3)
            if rm.status_code == 200:
                mems = rm.json()
                if isinstance(mems, list):
                    self.mirror_state["memories"] = mems
                    self._save_local_mirror()
                    self.signals.memories_updated.emit(mems)

            ra = self.http_session.get(f"{self._api_base(ip)}/api/alarms", timeout=3)
            if ra.status_code == 200:
                alarms = ra.json()
                if isinstance(alarms, list):
                    self.mirror_state["alarms"] = alarms
                    self._save_local_mirror()
                    self.signals.alarms_updated.emit(alarms)

            rp = self.http_session.get(f"{self._api_base(ip)}/api/personality", timeout=3)
            if rp.status_code == 200:
                pet = rp.json()
                if isinstance(pet, dict):
                    self.mirror_state["personality"] = pet
                    self._save_local_mirror()
                    self.signals.personality_updated.emit(pet)
        except Exception:
            pass

    def _apply_wifi_status_dict(self, data: dict, speak_on_new_reply: bool = True):
        if not isinstance(data, dict):
            return
        self.signals.telemetry_received.emit(data)

        pomo = {
            "active": data.get("pomo_active", False),
            "phase": data.get("pomo_phase") or ("FOCUS" if data.get("pomo_active") else "INACTIVE"),
            "rem_s": data.get("pomo_rem_s", 0),
            "total_s": int(data.get("pomo_total_s") or 1500),
            "goal": data.get("pomo_goal", "Foco")
        }
        self.signals.pomodoro_updated.emit(pomo)

        if "desk_clock" in data:
            self.signals.desk_clock_changed.emit(bool(data.get("desk_clock", False)))

        if "timer_rem_s" in data:
            rem_t = int(data.get("timer_rem_s", 0))
            self.signals.timer_updated.emit({
                "active": rem_t > 0,
                "rem_s": rem_t,
                "total_s": int(data.get("timer_total_s", max(60, rem_t))),
                "label": data.get("timer_label", "Timer")
            })

        if "affection" in data:
            self.signals.personality_updated.emit({
                "affection": data.get("affection", 65),
                "energy": data.get("energy", 85),
                "mood": data.get("mood", 15),
                "label": data.get("mood_label", "Animado")
            })

        reply = str(data.get("last_reply", "")).strip()
        if self.last_wifi_reply is None:
            # Inicializa na primeira leitura sem falar a frase antiga do boot
            self.last_wifi_reply = reply
        elif reply and reply != self.last_wifi_reply and speak_on_new_reply:
            # Se você falou com o Ciborgue pelo App Android, o PC também mostra e fala em sincronia!
            self.last_wifi_reply = reply
            self.signals.log_message.emit("<b>[Sincronia Wi-Fi]</b> Nova resposta detectada no ESP32.")
            self.signals.say_requested.emit(reply, "device")

    def _worker_loop(self):
        preferred_port = os.getenv("SERIAL_PORT", "AUTO")
        baud = int(os.getenv("BAUD_RATE", "115200"))

        next_lipsync = 0.0
        while self.running:
            # 1. Prioridade 1: Verifica se o cabo USB Serial está conectado
            usb_port = find_esp32_serial_port(preferred_port)
            if usb_port:
                if not self.ser or not self.ser.is_open:
                    try:
                        s = serial.Serial()
                        s.port = usb_port
                        s.baudrate = baud
                        s.timeout = 0.2
                        s.write_timeout = 0.05
                        s.dtr = False
                        s.rts = False
                        s.open()
                        self.ser = s
                        self.wifi_ip = None
                        self.signals.serial_status.emit(True, f"USB {usb_port}")
                        self.signals.log_message.emit(f"[Serial] Conectado ao ESP32-S3 na porta <b>{usb_port}</b>.")
                        time.sleep(0.4)
                        self.send_cmd("PING")
                        time.sleep(0.08)
                        self.send_cmd("CMD:GET_TLS_FINGERPRINT")
                        if not self.lan_fingerprint:
                            self.send_cmd("CMD:GET_TOKEN")
                    except Exception:
                        self.ser = None

                if self.ser and self.ser.is_open:
                    try:
                        now = time.monotonic()
                        if now >= next_lipsync:
                            next_lipsync = now + 0.020
                            self._send_latest_lipsync()
                        if self.ser.in_waiting > 0:
                            raw = self.ser.readline().decode("utf-8", errors="ignore").strip()
                            if raw:
                                self._handle_line(raw)
                        else:
                            time.sleep(0.005)
                        continue
                    except Exception:
                        try:
                            self.ser.close()
                        except Exception:
                            pass
                        self.ser = None

            # 2. Prioridade 2: Sem cabo USB -> Conecta automaticamente ao ESP32-S3 via Rede Wi-Fi!
            if not self.wifi_ip:
                peers = discover_all_esp32_wifi(timeout=1.0)
                authenticated = self._find_authenticated_peer(peers)
                if authenticated is None:
                    notice = "Procurando USB ou Wi-Fi (UDP 4210)..."
                    if peers:
                        notice = "Ciborgue encontrado. Confira o pareamento USB."
                    self.signals.serial_status.emit(False, notice)
                    time.sleep(1.5)
                    continue
                self.wifi_ip, initial_status = authenticated
                self.last_wifi_reply = None
                self._logged_401 = False
                self.signals.serial_status.emit(True, f"Wi-Fi {self.wifi_ip} (Sem Fio)")
                self._apply_wifi_status_dict(initial_status, speak_on_new_reply=True)
                continue

            # Polling leve via Wi-Fi a cada 0.85s (sem acordar o robo do Sono Conectado)
            try:
                with self.http_lock:
                    r = self.http_session.get(f"{self._api_base(self.wifi_ip)}/api/status", timeout=2.5)
                if r.status_code == 200:
                    if self._logged_401:
                        self._logged_401 = False
                        self.signals.serial_status.emit(True, f"Wi-Fi {self.wifi_ip} (Sem Fio)")
                    self._apply_wifi_status_dict(r.json(), speak_on_new_reply=True)
                    if time.time() - self.last_sync_tasks_ts > 8.0:
                        self.last_sync_tasks_ts = time.time()
                        self._sync_wifi_tasks_and_memories(self.wifi_ip)
                elif r.status_code in (401, 403):
                    self.signals.serial_status.emit(False, f"Wi-Fi {self.wifi_ip} · Token nao autorizado")
                    if not self._logged_401:
                        self._logged_401 = True
                        self.signals.log_message.emit(
                            f"<b>[Wi-Fi] HTTP {r.status_code}:</b> DEVICE_TOKEN recusado por {self.wifi_ip}. Conecte via cabo USB uma vez para sincronizar o token."
                        )
                time.sleep(0.85)
            except Exception:
                self.signals.serial_status.emit(False, f"Reconectando Wi-Fi ({self.wifi_ip})...")
                self.wifi_ip = None
                time.sleep(1.5)

    def _handle_line(self, line: str):
        if "waiting for download" in line.lower() or "download(usb/uart0)" in line.lower():
            try:
                self.ser.dtr = False
                self.ser.rts = True
                time.sleep(0.12)
                self.ser.rts = False
            except Exception:
                pass
            return

        if line.startswith("EVT:STATE="):
            st = line.split("=", 1)[1].strip()
            self.signals.state_changed.emit(st)
        elif line.startswith("EVT:EMOTION="):
            emo = line.split("=", 1)[1].strip()
            self.signals.emotion_changed.emit(emo)
        elif line.startswith("EVT:LED="):
            parts = line.split("=", 1)[1].split(",")
            if len(parts) >= 4:
                self.signals.led_changed.emit(int(parts[0]), int(parts[1]), int(parts[2]), parts[3])
        elif line.startswith("EVT:LAN_PAIR="):
            fingerprint, sep, token = line.split("=", 1)[1].partition(",")
            if not sep or not is_sha256_fingerprint(fingerprint) or not token:
                return
            if self.lan_fingerprint and self.lan_fingerprint != fingerprint:
                self.signals.log_message.emit("[Seguranca] A identidade TLS diverge do pareamento salvo.")
                return
            if self.lan_fingerprint == fingerprint and self.device_token == token:
                return
            with self.http_lock:
                try:
                    self.secure_store.set_lan_pairing(fingerprint, token)
                except Exception:
                    self.signals.log_message.emit("[Seguranca] Falha ao persistir o pareamento.")
                    return
                self.http_session.close()
                self.http_session = PinnedLanSession(fingerprint, token)
                self.lan_fingerprint = fingerprint
                self.device_token = token
            self.signals.log_message.emit("[Seguranca] Identidade HTTPS pareada via USB.")
        elif line.startswith("EVT:DEVICE_TOKEN="):
            tok = line.split("=", 1)[1].strip()
            if tok:
                self.set_device_token(tok, persist=True)
                self.signals.log_message.emit("[Seguranca] DEVICE_TOKEN sincronizado via USB Serial.")
        elif line.startswith("EVT:SAY="):
            msg = line.split("=", 1)[1].strip()
            self.signals.say_requested.emit(msg, "device")
        elif line.startswith("EVT:TELEMETRY="):
            raw_json = line.split("=", 1)[1].strip()
            try:
                data = json.loads(raw_json)
                if isinstance(data, dict):
                    ip_str = str(data.get("ip", "") or "").strip()
                    if data.get("wifi_ok") and ip_str and ip_str != "0.0.0.0":
                        self.device_wifi_ip = ip_str
                    elif "wifi_ok" in data and not data.get("wifi_ok"):
                        self.device_wifi_ip = None
                self.signals.telemetry_received.emit(data)
            except Exception:
                pass
        elif line.startswith("EVT:MEMORIES="):
            try:
                mems = json.loads(line.split("=", 1)[1].strip())
                self.mirror_state["memories"] = mems
                self._save_local_mirror()
                self.signals.memories_updated.emit(mems)
            except Exception:
                pass
        elif line.startswith("EVT:TASKS="):
            try:
                tasks = json.loads(line.split("=", 1)[1].strip())
                self.mirror_state["tasks"] = tasks
                self._save_local_mirror()
                self.signals.tasks_updated.emit(tasks)
            except Exception:
                pass
        elif line.startswith("EVT:POMODORO="):
            try:
                pomo = json.loads(line.split("=", 1)[1].strip())
                self.signals.pomodoro_updated.emit(pomo)
            except Exception:
                pass
        elif line.startswith("EVT:ALARMS="):
            try:
                alarms = json.loads(line.split("=", 1)[1].strip())
                if isinstance(alarms, list):
                    self.mirror_state["alarms"] = alarms
                    self._save_local_mirror()
                    self.signals.alarms_updated.emit(alarms)
            except Exception:
                pass
        elif line.startswith("EVT:PERSONALITY="):
            try:
                pet = json.loads(line.split("=", 1)[1].strip())
                if isinstance(pet, dict):
                    self.mirror_state["personality"] = pet
                    self._save_local_mirror()
                    self.signals.personality_updated.emit(pet)
            except Exception:
                pass
        elif line.startswith("EVT:DESK_CLOCK="):
            val = line.split("=", 1)[1].strip()
            self.signals.desk_clock_changed.emit(val in ("1", "true", "TRUE", "ON"))
        elif line.startswith("EVT:WIDGET="):
            try:
                wdata = json.loads(line.split("=", 1)[1].strip())
                self.signals.widget_triggered.emit(wdata)
            except Exception:
                pass
        elif line.startswith("EVT:PC="):
            try:
                pc_data = json.loads(line.split("=", 1)[1].strip())
                self.signals.pc_action_requested.emit(pc_data)
            except Exception:
                pass
        elif line.startswith("EVT:PET="):
            self.signals.pet_triggered.emit()
        elif line.startswith("EVT:INTERCOM="):
            try:
                idata = json.loads(line.split("=", 1)[1].strip())
                if isinstance(idata, dict):
                    self.signals.intercom_received.emit(idata)
            except Exception:
                pass
        elif line.startswith("EVT:MESH="):
            try:
                mdata = json.loads(line.split("=", 1)[1].strip())
                if isinstance(mdata, list):
                    self.signals.mesh_peers_updated.emit(mdata)
            except Exception:
                pass
        elif line.startswith("EVT:CAM_EVENT="):
            try:
                cdata = json.loads(line.split("=", 1)[1].strip())
                if isinstance(cdata, dict):
                    self.signals.camera_event_logged.emit(cdata)
            except Exception:
                pass
        elif line.startswith("EVT:LOG="):
            msg = line.split("=", 1)[1].strip()
            self.signals.log_message.emit(f"<span style='color:#94a3b8'>[ESP32] {msg}</span>")
        elif line.startswith("EVT:TIMER="):
            info = line.split("=", 1)[1].strip()
            parts = info.split(",", 1)
            try:
                rem_s = max(0, int(parts[0].strip()))
            except Exception:
                rem_s = 0
            label = parts[1].strip() if len(parts) > 1 else ""
            self.signals.timer_updated.emit({
                "active": rem_s > 0,
                "rem_s": rem_s,
                "total_s": max(1, rem_s) if rem_s > 0 else 60,
                "label": label or "Timer"
            })
            if rem_s > 0:
                self.signals.log_message.emit(f"<span style='color:#fbbf24'>[Timer] Agendado no ESP32: {rem_s}s ({label or 'Timer'})</span>")
            else:
                self.signals.log_message.emit("<span style='color:#94a3b8'>[Timer] Finalizado no ESP32.</span>")
        else:
            raw_markers = (
                "rst:",
                "Brownout",
                "Guru Meditation",
                "abort()",
                "assert failed",
                "Task watchdog",
                "Interrupt wdt",
                "wifi:Error!",
            )
            if any(marker in line for marker in raw_markers):
                safe_line = html.escape(line)
                self.signals.log_message.emit(f"<span style='color:#f87171'>[ESP32-SYS] {safe_line}</span>")
