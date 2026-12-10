from __future__ import annotations

import os
import threading
import time
from dotenv import set_key
from PySide6.QtCore import Qt, QTimer, QUrl
from PySide6.QtGui import QDesktopServices
from PySide6.QtWidgets import (
    QApplication,
    QFrame,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QPushButton,
    QScrollArea,
    QStackedWidget,
    QVBoxLayout,
    QWidget,
)

from app.audio_tts import AudioTtsManager
from app.camera_bridge import CameraBridgeService
from app.camera_discovery import probe_camera_protocol, scan_subnet_cameras
from app.config import APP_BRAND, APP_VERSION, ENV_PATH
from app.diagnostics import generate_diagnostic_report
from app.face_canvas import FaceCanvas296x240
from app.logging_service import StructuredLogger, get_logger
from app.mesh_manager import MeshNetworkManager
from app.mic_listener import MicrophoneListener, list_input_microphones
from app.pc_controller import PcController
from app.secure_store import SecureLocalStore
from app.serial_bridge import SerialBridgeManager
from app.sfx import play_sfx_async
from app.signals import BridgeSignals
from app.ui.dialogs import ConfirmDialog, ToastBanner
from app.ui.icons import make_icon
from app.ui.pages import AssistantPage, CamerasPage, MeshPage, OpsPage, SystemPage
from app.ui.stage_panel import StagePanel
from app.ui.theme import ThemeManager
from app.updater import GITHUB_RELEASES_PAGE, UpdateCheckResult, WorkbenchUpdater


class CiborgueWorkbenchWindow(QMainWindow):
    """Janela principal da Bancada Virtual Proposta A (Estudio de Bancada 296x240)."""

    def __init__(self, auto_start_services: bool = True, theme_name: str | None = None):
        super().__init__()
        self.auto_start_services = auto_start_services
        self.logger: StructuredLogger = get_logger()
        self.theme_manager = ThemeManager(initial=theme_name)
        self.secure_store = SecureLocalStore()
        self.signals = BridgeSignals()
        self.updater = WorkbenchUpdater()
        self._latest_update_result: UpdateCheckResult | None = None
        self._update_silent_check = False
        self._update_cancel_event = threading.Event()
        self._pending_apply_action = None
        self.serial_bridge = SerialBridgeManager(self.signals)
        self.pc_controller = PcController(self.signals)

        self.setWindowTitle(f"Ciborgue ESP32-S3 — Bancada Estúdio v{APP_VERSION}")
        self.resize(1340, 810)
        self.setMinimumSize(1180, 760)

        self.mesh_manager = MeshNetworkManager(
            local_id="bancada-pc",
            local_name="Bancada-PC",
            mesh_key=self.secure_store.get_mesh_key(),
            on_peers_changed=lambda peers: self.signals.mesh_peers_updated.emit(peers),
            on_intercom=lambda payload: self.signals.intercom_received.emit(payload),
            on_event_log=lambda txt: self.signals.log_message.emit(f"<b>[Rede]</b> {txt}"),
            on_send_esp_api=lambda path, body: threading.Thread(
                target=self.serial_bridge.post_api, args=(path, body), daemon=True
            ).start(),
        )

        self.camera_bridge = CameraBridgeService(
            store=self.secure_store,
            on_frame_ready=lambda cid, jpg: self.signals.camera_frame_ready.emit(cid, jpg),
            on_event_logged=lambda ev: self.signals.camera_event_logged.emit(ev),
            on_sentinel_alert=self._handle_sentinel_alert_bg,
            on_patrol_switch=self._handle_patrol_switch_bg,
        )

        self._rail_buttons: list[tuple[str, str, QPushButton]] = []
        self._active_page_idx = 0

        self._build_ui()
        self._apply_theme()

        self.tts_manager = AudioTtsManager(
            signals=self.signals,
            send_serial_fn=self.serial_bridge.send_cmd,
            get_api_key_fn=self._get_current_api_key,
            get_emotion_fn=lambda: self.face_canvas.emotion,
        )
        mics = list_input_microphones() if auto_start_services else []
        self.mic_listener = MicrophoneListener(
            signals=self.signals,
            send_serial_fn=self.serial_bridge.send_cmd,
            is_tts_busy_fn=lambda: (
                self.tts_manager.is_busy()
                or self.face_canvas.state == "SPEAK"
                or bool(self.face_canvas.telemetry.get("tts_speaking", False))
                or bool(self.face_canvas.telemetry.get("mic_listening", False))
            ),
            get_api_key_fn=self._get_current_api_key,
        ) if auto_start_services else None
        if mics:
            self.stage_panel.cmb_mic.clear()
            for dev_id, dev_name in mics:
                self.stage_panel.cmb_mic.addItem(dev_name, userData=dev_id)

        self._connect_signals()
        self._load_initial_mirror_state()

        if self.auto_start_services:
            self.serial_bridge.start()
            self.tts_manager.start()
            pc_mic_enabled = str(os.getenv("CIBORGUE_AUDIO_INPUT", "device") or "device").strip().lower() == "pc"
            if self.mic_listener and pc_mic_enabled:
                self.mic_listener.start()
            self.mesh_manager.start()
            self.camera_bridge.start()

        self.cameras_page.set_cameras(self.camera_bridge.list_cameras())
        self.system_page.set_bridge_info(self.camera_bridge.port, len(self.camera_bridge.list_cameras()))
        self.mesh_page.update_peers(self.mesh_manager.get_peers())
        self.logger.info("ui", "startup", "Bancada Proposta A inicializada", meta={"theme": self.theme_manager.current})

        if self.auto_start_services and self.updater.get_auto_check_enabled():
            QTimer.singleShot(2500, lambda: self.on_check_updates(silent=True))

    def _build_ui(self):
        central = QWidget()
        self.setCentralWidget(central)
        shell = QVBoxLayout(central)
        shell.setContentsMargins(0, 0, 0, 0)
        shell.setSpacing(0)

        # Barra superior global
        topbar = QFrame()
        topbar.setProperty("surface", "topbar")
        tb = QHBoxLayout(topbar)
        tb.setContentsMargins(16, 10, 16, 10)
        tb.setSpacing(10)

        lbl_app = QLabel("Ciborgue Bancada")
        lbl_app.setProperty("role", "title")
        tb.addWidget(lbl_app)

        self.lbl_conn_badge = QLabel("Procurando USB ou Wi-Fi...")
        self.lbl_conn_badge.setProperty("role", "status")
        tb.addWidget(self.lbl_conn_badge)

        self.lbl_mesh_badge = QLabel("0 Ciborgues na LAN")
        self.lbl_mesh_badge.setProperty("role", "status")
        tb.addWidget(self.lbl_mesh_badge)

        tb.addStretch(1)

        self.lbl_telemetry_badge = QLabel("Temp -- C | RAM -- KB | PSRAM -- KB")
        self.lbl_telemetry_badge.setProperty("role", "status")
        tb.addWidget(self.lbl_telemetry_badge)

        self.btn_top_update = QPushButton("Atualizar")
        self.btn_top_update.setObjectName("btnTopUpdate")
        self.btn_top_update.setProperty("variant", "primary")
        self.btn_top_update.setVisible(False)
        self.btn_top_update.clicked.connect(lambda: self.select_page(4))
        tb.addWidget(self.btn_top_update)

        self.btn_top_theme = QPushButton("Tema Claro" if self.theme_manager.current == "dark" else "Tema Escuro")
        self.btn_top_theme.clicked.connect(self.toggle_theme)
        tb.addWidget(self.btn_top_theme)

        btn_top_listen = QPushButton("Ouvir Agora")
        btn_top_listen.setProperty("variant", "primary")
        btn_top_listen.clicked.connect(self.on_trigger_listen_now)
        tb.addWidget(btn_top_listen)

        shell.addWidget(topbar)

        # Corpo em 3 zonas: Rail Lateral | Palco Fixo 296x240 | Workspace Contextual
        body = QWidget()
        body_lay = QHBoxLayout(body)
        body_lay.setContentsMargins(12, 12, 12, 12)
        body_lay.setSpacing(12)

        # Zona 1: Left Navigation Rail
        rail = QFrame()
        rail.setProperty("surface", "rail")
        rail.setFixedWidth(196)
        rl = QVBoxLayout(rail)
        rl.setContentsMargins(10, 12, 10, 12)
        rl.setSpacing(6)

        nav_items = [
            ("ops", "ops", "Operação e Chat"),
            ("assistant", "assistant", "Assistente NVS"),
            ("mesh", "mesh", "Rede Ciborgues"),
            ("cams", "camera", "Câmeras Wi-Fi"),
            ("system", "system", "NVS e Diagnóstico"),
        ]
        for idx, (slug, icon_name, label) in enumerate(nav_items):
            btn = QPushButton(label)
            btn.setObjectName(f"rail_{slug}")
            btn.setProperty("variant", "rail")
            btn.setProperty("active", "true" if idx == 0 else "false")
            btn.clicked.connect(lambda _, i=idx: self.select_page(i))
            rl.addWidget(btn)
            self._rail_buttons.append((slug, icon_name, btn))

        rl.addStretch(1)

        self.lbl_brand_ver = QLabel(f"Versão {APP_VERSION}")
        self.lbl_brand_ver.setProperty("role", "muted")
        rl.addWidget(self.lbl_brand_ver)

        self.lbl_brand_sign = QLabel(APP_BRAND)
        self.lbl_brand_sign.setObjectName("BrandSignatureLabel")
        self.lbl_brand_sign.setProperty("role", "subtitle")
        rl.addWidget(self.lbl_brand_sign)

        body_lay.addWidget(rail)

        # Zona 2: Palco Fixo 296x240 (escala 1.25x = 370x300) dentro de QScrollArea anti-esmagamento
        self.face_canvas = FaceCanvas296x240(
            on_pet_callback=lambda: self.serial_bridge.send_cmd("CMD:PET"),
            on_tap_callback=self.on_canvas_tap,
            parent=self,
            preview_scale=1.25,
        )
        self.stage_panel = StagePanel(
            face_canvas=self.face_canvas,
            mic_list=[],
            on_emotion_selected=self.apply_selected_emotion,
            on_led_selected=lambda v: self.serial_bridge.send_cmd(f"CMD:COLOR={v}"),
            on_toggle_desk_clock=self.toggle_desk_clock,
            on_show_tasks=self.on_show_tasks_card,
            on_show_mood=self.on_show_mood_card,
            on_pet=lambda: self.serial_bridge.send_cmd("CMD:PET"),
            on_brightness_apply=lambda lvl: self.serial_bridge.send_cmd(f"CMD:TFT_BRI={lvl}"),
            on_voice_changed=self.on_voice_changed,
            on_mic_changed=self.on_mic_changed,
            on_test_voice=lambda: self.on_say_requested(
                "Oi! Teste de voz direto pelo alto-falante do Ciborgue.",
                origin="pc",
            ),
            on_listen_now=self.on_trigger_listen_now,
            on_wake_thresh_apply=lambda pct: self.serial_bridge.send_cmd(f"CMD:WAKE_THRESH={pct}"),
            parent=self,
        )
        stage_scroll = QScrollArea()
        stage_scroll.setWidgetResizable(True)
        stage_scroll.setFrameShape(QFrame.NoFrame)
        stage_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        stage_scroll.setWidget(self.stage_panel)
        stage_scroll.setFixedWidth(442)
        body_lay.addWidget(stage_scroll)

        # Zona 3: Workspace Contextual
        ws_col = QVBoxLayout()
        ws_col.setSpacing(10)

        self.toast_banner = ToastBanner(self)
        ws_col.addWidget(self.toast_banner)

        self.stack = QStackedWidget()
        self.ops_page = OpsPage(
            on_send_chat=self.on_send_chat,
            on_clear_history=self.on_clear_history,
            parent=self,
        )
        self.assistant_page = AssistantPage(
            send_serial_fn=self.serial_bridge.send_cmd,
            trigger_widget_fn=self.face_canvas.show_holographic_widget,
            parent=self,
        )
        self.mesh_page = MeshPage(
            on_discover=self.on_mesh_discover,
            on_toggle_virtual=self.mesh_manager.enable_virtual_peer,
            on_save_mesh_config=self.on_save_mesh_config,
            on_send_emotion=self.on_mesh_send_emotion,
            on_send_intercom=self.on_mesh_send_intercom,
            on_squad_sync=self.on_mesh_squad_sync,
            on_start_dialog=self.on_mesh_start_dialog,
            on_send_choreo=self.on_mesh_send_choreo,
            initial_mesh_key=self.secure_store.get_mesh_key(),
            parent=self,
        )
        self.cameras_page = CamerasPage(
            on_scan_network=self.on_scan_cameras,
            on_probe_protocol=self.on_probe_camera_protocol,
            on_save_camera=self.on_save_camera,
            on_remove_camera=self.on_remove_camera,
            on_send_to_visor=self.on_send_camera_to_visor,
            on_close_visor=self.on_close_camera_visor,
            on_analyze_vision=self.on_analyze_camera_vision,
            on_toggle_sentinel=self.on_toggle_sentinel,
            on_toggle_patrol=self.on_toggle_patrol,
            on_add_local_source=self.on_add_local_camera_source,
            parent=self,
        )
        self.system_page = SystemPage(
            on_save_nvs=self.save_and_provision_nvs,
            on_toggle_theme=self.toggle_theme,
            on_log_level_changed=self.on_log_level_changed,
            on_generate_diagnostic=self.on_generate_diagnostic,
            on_check_updates=lambda: self.on_check_updates(silent=False),
            on_apply_update=self.on_apply_update,
            on_cancel_update=self.on_cancel_update,
            on_skip_update=self.on_skip_update,
            on_open_release_page=self.on_open_release_page,
            on_auto_update_toggled=self.on_auto_update_toggled,
            initial_theme=self.theme_manager.current,
            initial_log_level=self.logger.get_level_name(),
            initial_auto_update=self.updater.get_auto_check_enabled(),
            parent=self,
        )

        self.stack.addWidget(self.ops_page)
        self.stack.addWidget(self.assistant_page)
        self.stack.addWidget(self.mesh_page)
        self.stack.addWidget(self.cameras_page)
        self.stack.addWidget(self.system_page)

        ws_col.addWidget(self.stack, stretch=1)
        body_lay.addLayout(ws_col, stretch=1)

        shell.addWidget(body, stretch=1)

    def select_page(self, idx: int):
        self._active_page_idx = max(0, min(self.stack.count() - 1, idx))
        self.stack.setCurrentIndex(self._active_page_idx)
        for i, (_slug, _icon, btn) in enumerate(self._rail_buttons):
            btn.setProperty("active", "true" if i == self._active_page_idx else "false")
            btn.style().unpolish(btn)
            btn.style().polish(btn)
        self.logger.debug("ui", "navigate", f"Pagina selecionada: idx={self._active_page_idx}")

    def _apply_theme(self):
        app = QApplication.instance()
        qss = self.theme_manager.stylesheet()
        if app is not None:
            app.setStyleSheet(qss)
        else:
            self.setStyleSheet(qss)

        tok = self.theme_manager.tokens()
        for idx, (_slug, icon_name, btn) in enumerate(self._rail_buttons):
            col = tok["accent_cyan"] if idx == self._active_page_idx else tok["ink_secondary"]
            btn.setIcon(make_icon(icon_name, col, 16))
        if hasattr(self, "btn_top_theme"):
            self.btn_top_theme.setText("Tema Claro" if self.theme_manager.current == "dark" else "Tema Escuro")
        if hasattr(self, "btn_top_update"):
            self.btn_top_update.setIcon(make_icon("download", tok["accent_cyan_ink"], 14))
        if hasattr(self, "system_page"):
            self.system_page.sync_theme_button(self.theme_manager.current)

    def toggle_theme(self):
        new_mode = self.theme_manager.toggle()
        self._apply_theme()
        self.logger.info("ui", "toggle_theme", f"Tema alternado para {new_mode}")
        self.toast_banner.show_message("info", f"Tema alterado para {'Claro' if new_mode == 'light' else 'Escuro'}.")

    def _connect_signals(self):
        self.signals.state_changed.connect(self.on_state_changed)
        self.signals.emotion_changed.connect(self.on_emotion_changed)
        self.signals.led_changed.connect(self.on_led_changed)
        self.signals.say_requested.connect(self.on_say_requested)
        self.signals.speech_playback_started.connect(self.on_speech_playback_started)
        self.signals.telemetry_received.connect(self.on_telemetry_received)
        self.signals.log_message.connect(self.append_log)
        self.signals.serial_status.connect(self.on_serial_status)
        self.signals.mic_level_changed.connect(self.stage_panel.bar_mic.setValue)
        self.signals.conv_window_changed.connect(self.on_conv_window_changed)
        self.signals.audio_lipsync_frame.connect(self.face_canvas.set_audio_lipsync)
        self.signals.audio_lipsync_frame.connect(self.serial_bridge.queue_lipsync, Qt.ConnectionType.DirectConnection)

        self.signals.memories_updated.connect(self.assistant_page.update_memories_list)
        self.signals.tasks_updated.connect(self.on_tasks_updated)
        self.signals.pomodoro_updated.connect(self.on_pomodoro_updated)
        self.signals.widget_triggered.connect(self.face_canvas.show_holographic_widget)
        self.signals.pc_action_requested.connect(self.pc_controller.execute_from_esp32)
        self.signals.pet_triggered.connect(self.on_pet_triggered)
        self.signals.alarms_updated.connect(self.on_alarms_updated)
        self.signals.personality_updated.connect(self.on_personality_updated)
        self.signals.desk_clock_changed.connect(self.on_desk_clock_changed)
        self.signals.timer_updated.connect(self.on_timer_updated)

        self.signals.mesh_peers_updated.connect(self.on_mesh_peers_updated)
        self.signals.intercom_received.connect(self.on_intercom_received)
        self.signals.camera_frame_ready.connect(self.on_camera_frame_ready)
        self.signals.camera_event_logged.connect(self.on_camera_event_logged)
        self.signals.toast_requested.connect(self.toast_banner.show_message)
        self.signals.update_check_finished.connect(self.on_update_check_finished)
        self.signals.update_progress.connect(self.on_update_progress)
        self.signals.update_apply_finished.connect(self.on_update_apply_finished)

    def _load_initial_mirror_state(self):
        mirror = self.serial_bridge.mirror_state
        self.assistant_page.update_memories_list(mirror.get("memories", []))
        self.assistant_page.update_tasks_list(mirror.get("tasks", []))
        self.face_canvas.tasks_cache = mirror.get("tasks", [])
        self.on_alarms_updated(mirror.get("alarms", []))
        if isinstance(mirror.get("personality"), dict):
            self.on_personality_updated(mirror["personality"])

    def _get_current_api_key(self) -> str:
        return self.system_page.inp_key.text().strip() or os.getenv("GEMINI_API_KEY", "").strip()

    def on_canvas_tap(self, action: str):
        if action == "ALARM_STOP":
            self.serial_bridge.send_cmd("CMD:ALARM_STOP")
            self.append_log("<b>[Alarme]</b> Alarme silenciado pelo toque na tela.", category="Sistema")
        elif action == "DESK_CLOCK_OFF":
            self.serial_bridge.send_cmd("CMD:DESK_CLOCK=0")
            self.on_desk_clock_changed(False)
        elif action == "WIDGET_CLOSE":
            self.serial_bridge.send_cmd("CMD:WIDGET_CLOSE")

    def toggle_desk_clock(self):
        nxt = not self.face_canvas.desk_clock_active
        self.serial_bridge.send_cmd(f"CMD:DESK_CLOCK={'1' if nxt else '0'}")
        self.on_desk_clock_changed(nxt)

    def on_show_tasks_card(self):
        self.serial_bridge.send_cmd("CMD:TASKS_CARD")
        self.face_canvas.show_holographic_widget({"type": "TASKS"})

    def on_show_mood_card(self):
        self.serial_bridge.send_cmd("CMD:MOOD_CARD")
        self.face_canvas.show_holographic_widget({"type": "MOOD", **self.face_canvas.personality_state})

    def on_alarms_updated(self, alarms: list):
        self.face_canvas.update_alarms_cache(alarms)
        self.assistant_page.update_alarms_list(alarms)

    def on_personality_updated(self, pet: dict):
        self.face_canvas.update_personality_state(pet)
        self.assistant_page.update_personality_status(pet)

    def on_desk_clock_changed(self, active: bool):
        self.face_canvas.set_desk_clock(active)
        self.stage_panel.set_desk_clock_ui(active)
        self.assistant_page.set_desk_clock_ui(active)

    def on_timer_updated(self, tdata: dict):
        self.face_canvas.update_timer_state(tdata)

    def on_tasks_updated(self, tasks: list):
        self.face_canvas.tasks_cache = tasks
        self.assistant_page.update_tasks_list(tasks)

    def on_pomodoro_updated(self, pomo: dict):
        self.face_canvas.update_pomodoro_overlay(pomo)
        self.assistant_page.update_pomodoro_status(pomo)

    def on_pet_triggered(self):
        self.face_canvas.trigger_emotion_impulse("LOVE")
        self.append_log("<b>[Carinho]</b> O Ciborgue recebeu carinho na cabeca (GPIO 1 / Tela).", category="Conversa")

    def _using_device_audio(self) -> bool:
        out_mode = str(os.getenv("CIBORGUE_AUDIO_OUTPUT", "device") or "device").strip().lower()
        return out_mode != "pc" and bool(self.face_canvas.telemetry.get("sfx_physical", True))

    def on_voice_changed(self, idx: int):
        voice_code = self.stage_panel.cmb_voice.itemData(idx) or "Puck"
        self.tts_manager.selected_voice = voice_code
        if not str(voice_code).startswith("Edge-"):
            self.serial_bridge.send_cmd(f"CMD:TTS_VOICE={voice_code}")
        self.append_log(f"Voz alterada para <b>{self.stage_panel.cmb_voice.currentText()}</b>.", category="Sistema")

    def on_mic_changed(self, idx: int):
        if self.mic_listener is None:
            return
        dev_id = self.stage_panel.cmb_mic.itemData(idx)
        self.mic_listener.change_device(dev_id)
        self.append_log(f"Microfone alterado para <b>{self.stage_panel.cmb_mic.currentText()}</b>.", category="Sistema")

    def on_trigger_listen_now(self):
        pc_mic = str(os.getenv("CIBORGUE_AUDIO_INPUT", "device") or "device").strip().lower() == "pc"
        serial_conn = self.serial_bridge.ser
        device_connected = bool(self.serial_bridge.wifi_ip or (serial_conn and serial_conn.is_open))
        if not pc_mic and device_connected and bool(self.face_canvas.telemetry.get("sfx_physical", True)):
            self.serial_bridge.send_cmd("CMD:LISTEN")
            self.append_log("<b>[ESP32 INMP441]</b> Escuta ativada diretamente no robo.", category="Conversa")
            return
        if self.mic_listener is not None:
            self.mic_listener.trigger_push_to_talk()
        self.append_log("<b>[Push-to-Talk]</b> Microfone ativado para comando de voz.", category="Conversa")

    def on_conv_window_changed(self, until_ts: float):
        self.face_canvas.continuous_until = until_ts
        if self.mic_listener is not None:
            self.mic_listener.set_continuous_window(until_ts)

    def append_log(self, msg: str, category: str | None = None):
        self.ops_page.append_log(msg, category=category)

    def on_serial_status(self, connected: bool, port_info: str):
        self.lbl_conn_badge.setText(port_info if connected else f"Desconectado · {port_info}")

    def on_state_changed(self, state: str):
        if state == "SPEAK" and not self.tts_manager.is_playing and not self._using_device_audio():
            return
        self.face_canvas.state = state
        if state == "THINK" and not self._using_device_audio() and not self.face_canvas.telemetry.get("sfx_mute", False):
            play_sfx_async("think")

    def apply_selected_emotion(self, index: int):
        emotion = self.stage_panel.cmb_emotion.itemData(index)
        if not emotion:
            return
        serial_conn = self.serial_bridge.ser
        if not (self.serial_bridge.wifi_ip or (serial_conn and serial_conn.is_open)):
            self.on_emotion_changed(emotion)
        self.serial_bridge.send_cmd(f"CMD:EMOTION={emotion}")

    def on_emotion_changed(self, emotion: str):
        self.face_canvas.trigger_emotion_impulse(emotion)
        self.stage_panel.set_emotion_code(emotion)

    def on_led_changed(self, r: int, g: int, b: int, mode: str):
        self.face_canvas.led_rgb = (r, g, b)
        self.face_canvas.led_mode = mode

    def on_say_requested(self, text: str, origin: str = "unknown"):
        clean = (text or "").strip()
        if not clean:
            return
        audio_output = str(os.getenv("CIBORGUE_AUDIO_OUTPUT", "device") or "device").strip().lower()
        if audio_output not in ("device", "auto", "pc"):
            audio_output = "device"
        has_physical_audio = bool(self.face_canvas.telemetry.get("sfx_physical", True))
        serial_conn = self.serial_bridge.ser
        device_connected = bool(self.serial_bridge.wifi_ip or (serial_conn and serial_conn.is_open))

        if origin in ("device", "unknown"):
            if audio_output != "pc" and has_physical_audio:
                self.append_log(f"<b>CIBORGUE (ESP32):</b> {clean}", category="Conversa")
                return
        elif origin == "pc":
            if audio_output in ("device", "auto") and has_physical_audio and device_connected:
                single_line = " ".join(clean.split())[:320]
                self.append_log(f"<b>CIBORGUE (ESP32):</b> {single_line}", category="Conversa")
                self.serial_bridge.send_cmd(f"CMD:SAY={single_line}")
                return
            if audio_output == "device" and has_physical_audio:
                self.append_log(f"<b>CIBORGUE (ESP32 offline):</b> {clean}", category="Conversa")
                return

        if self.face_canvas.state != "SPEAK":
            self.face_canvas.state = "THINK"
        self.tts_manager.enqueue(clean)

    def on_speech_playback_started(self, text: str):
        self.face_canvas.state = "SPEAK"
        self.append_log(f"<b>CIBORGUE ({self.tts_manager.selected_voice}):</b> {text}", category="Conversa")

    def on_telemetry_received(self, data: dict):
        self.face_canvas.telemetry.update(data)
        brightness = data.get("tft_brightness")
        if isinstance(brightness, int):
            self.stage_panel.sync_brightness_from_device(brightness)
        wake_thresh = data.get("wake_thresh")
        if isinstance(wake_thresh, int) and not isinstance(wake_thresh, bool):
            self.stage_panel.sync_wake_thresh_from_device(wake_thresh)

        new_state = data.get("state", self.face_canvas.state)
        if not self.tts_manager.is_busy() and (new_state != "SPEAK" or self._using_device_audio()):
            self.face_canvas.state = new_state

        new_emo = data.get("emotion", self.face_canvas.emotion)
        if new_emo != self.face_canvas.emotion:
            self.on_emotion_changed(new_emo)

        self.face_canvas.led_rgb = (data.get("led_r", 0), data.get("led_g", 80), data.get("led_b", 255))

        if "timer_rem_s" in data:
            rem_t = int(data.get("timer_rem_s", 0))
            self.face_canvas.update_timer_state({
                "active": rem_t > 0,
                "rem_s": rem_t,
                "total_s": int(data.get("timer_total_s", max(60, rem_t))),
                "label": data.get("timer_label", "Timer"),
            })
        if "desk_clock" in data:
            self.on_desk_clock_changed(bool(data.get("desk_clock", False)))
        if "alarm_ringing" in data:
            is_ring = bool(data.get("alarm_ringing", False))
            if not is_ring and self.face_canvas.alarm_ringing:
                self.face_canvas.show_holographic_widget({"type": "NONE"})
            self.face_canvas.alarm_ringing = is_ring
        if "affection" in data:
            self.on_personality_updated({
                "affection": data.get("affection", 65),
                "energy": data.get("energy", 85),
                "mood": data.get("mood", 15),
                "label": data.get("mood_label", "Animado"),
            })

        temp_c = float(data.get("temp_c", 0.0) or 0.0)
        heap_kb = int(data.get("heap_kb", 0) or 0)
        psram_kb = int(data.get("psram_kb", 0) or 0)
        self.lbl_telemetry_badge.setText(f"Temp {temp_c:.1f} C | RAM {heap_kb} KB | PSRAM {psram_kb} KB")

    def on_send_chat(self, text: str):
        self.append_log(f"<b>VOCE:</b> {text}", category="Conversa")
        self.serial_bridge.send_cmd(f"MIC:{text}")

    def on_clear_history(self):
        dlg = ConfirmDialog(
            "Limpar historico do dialogo",
            "Deseja limpar o historico recente de conversa na RAM do ESP32-S3 e no painel?",
            confirm_text="Limpar",
            parent=self,
        )
        if dlg.exec() == ConfirmDialog.Accepted:
            self.serial_bridge.send_cmd("CMD:CLEAR_HISTORY")
            self.ops_page.clear_logs()
            self.toast_banner.show_message("info", "Historico limpo no painel e enviado comando ao ESP32.")

    # ==================== MULTI-CIBORGUE ====================
    def on_mesh_discover(self):
        peers = self.mesh_manager.discover_peers()
        self.mesh_page.update_peers(peers)
        self.mesh_page.set_status_text("Varredura Multi-Ciborgue disparada na LAN.")

    def on_save_mesh_config(self, device_name: str, mesh_key: str):
        self.secure_store.set_mesh_key(mesh_key)
        self.mesh_manager.set_mesh_key(mesh_key)
        if device_name:
            self.serial_bridge.send_cmd(f"CMD:IDENTITY={device_name}|LAN")
        self.serial_bridge.send_cmd(f"CMD:MESH_KEY={mesh_key}")
        self.toast_banner.show_message("success", "Identidade e chave de grupo LAN aplicadas.")
        self.mesh_page.set_status_text("Configuracao Multi-Ciborgue atualizada e sincronizada.")

    def on_mesh_send_emotion(self, emotion: str, target_id: str):
        self.mesh_manager.send_emotion_pulse(emotion, target_id)
        self.mesh_page.set_status_text(f"Contagio emocional '{emotion}' enviado para {target_id}.")

    def on_mesh_send_intercom(self, message: str, target_id: str):
        self.mesh_manager.send_intercom(message, target_id)
        self.face_canvas.show_holographic_widget({"type": "INTERCOM", "from": "Bancada", "message": message}, duration_sec=8.0)
        self.mesh_page.set_status_text(f"Recado enviado para {target_id}: '{message}'.")

    def on_mesh_squad_sync(self, kind: str, data: dict, target_id: str):
        self.mesh_manager.send_squad_sync(kind, data, target_id)
        self.mesh_page.set_status_text(f"Rotina em Squad '{kind}' sincronizada para {target_id}.")

    def on_mesh_start_dialog(self, topic: str, target_id: str):
        ok, msg = self.mesh_manager.start_dialog(topic, target_id)
        self.mesh_page.set_status_text(msg)
        self.toast_banner.show_message("info" if ok else "warning", msg)

    def on_mesh_send_choreo(self, mode: str, target_id: str):
        self.mesh_manager.send_choreo(mode, target_id)
        if mode == "eye_pass":
            self.face_canvas.show_holographic_widget({"type": "EYE_PASS", "direction": 1}, duration_sec=3.0)
        elif mode == "rps_game":
            self.face_canvas.show_holographic_widget(
                {"type": "MINIGAME", "title": "PEDRA-PAPEL-TESOURA", "line1": "Sua jogada: Pedra", "line2": "Sinal enviado ao Squad"},
                duration_sec=6.0,
            )
        self.mesh_page.set_status_text(f"Coreografia/jogo '{mode}' enviado para {target_id}.")

    def on_mesh_peers_updated(self, peers: list):
        self.mesh_page.update_peers(peers)
        self.lbl_mesh_badge.setText(f"{len(peers)} Ciborgue(s) na LAN")

    def on_intercom_received(self, payload: dict):
        sender = payload.get("from", "Colega LAN")
        msg = payload.get("message", "")
        self.face_canvas.show_holographic_widget({"type": "INTERCOM", "from": sender, "message": msg}, duration_sec=9.0)
        self.append_log(f"<b>[Intercomunicador · {sender}]</b> {msg}", category="Rede")

    # ==================== CAMERAS WI-FI ====================
    def on_scan_cameras(self):
        self.cameras_page.btn_scan.setEnabled(False)
        self.toast_banner.show_message("info", "Escaneando cameras ONVIF e RTSP na rede Wi-Fi...")

        def _worker():
            found = scan_subnet_cameras()
            self.signals.camera_event_logged.emit({"kind": "SCAN", "cam_name": "Rede", "summary": f"{len(found)} dispositivo(s) encontrado(s)", "discovered": found, "ts": time.strftime("%H:%M:%S")})

        threading.Thread(target=_worker, daemon=True).start()

    def on_probe_camera_protocol(self, form_data: dict):
        self.cameras_page.btn_probe.setEnabled(False)
        self.cameras_page.lbl_probe_status.setText("Testando rotas HTTP JPEG e RTSP...")

        def _worker():
            res = probe_camera_protocol(**form_data)
            self.signals.camera_event_logged.emit({"kind": "PROBE", "cam_name": form_data.get("ip", ""), "summary": res.get("summary", ""), "probe_result": res, "ts": time.strftime("%H:%M:%S")})

        threading.Thread(target=_worker, daemon=True).start()

    def on_save_camera(self, cam_data: dict):
        saved = self.camera_bridge.upsert_camera(cam_data)
        self.cameras_page.set_cameras(self.camera_bridge.list_cameras())
        self.system_page.set_bridge_info(self.camera_bridge.port, len(self.camera_bridge.list_cameras()))
        self._sync_cameras_to_esp()
        self.toast_banner.show_message("success", f"Camera '{saved['name']}' salva com senha protegida via DPAPI.")

    def on_remove_camera(self, cam_id: str):
        dlg = ConfirmDialog(
            "Remover camera",
            "Deseja remover esta camera cadastrada do cofre local DPAPI?",
            confirm_text="Remover",
            danger=True,
            parent=self,
        )
        if dlg.exec() == ConfirmDialog.Accepted:
            self.camera_bridge.remove_camera(cam_id)
            self.cameras_page.set_cameras(self.camera_bridge.list_cameras())
            self.system_page.set_bridge_info(self.camera_bridge.port, len(self.camera_bridge.list_cameras()))
            self._sync_cameras_to_esp()

    def _sync_cameras_to_esp(self):
        profiles = self.camera_bridge.export_esp_profiles()
        threading.Thread(
            target=lambda: self.serial_bridge.post_api("/api/cameras", {"action": "sync", "cameras": profiles}),
            daemon=True,
        ).start()

    def on_add_local_camera_source(self):
        cam, desc = self.camera_bridge.add_local_test_or_webcam()
        self.cameras_page.set_cameras(self.camera_bridge.list_cameras())
        self.cameras_page.select_camera_by_id(cam["id"])
        self.system_page.set_bridge_info(self.camera_bridge.port, len(self.camera_bridge.list_cameras()))
        self._sync_cameras_to_esp()
        self.cameras_page.lbl_probe_status.setText(desc)
        self.toast_banner.show_message("success", desc)

    def on_send_camera_to_visor(self, cam_id: str):
        def _worker():
            self.camera_bridge.warm_camera(cam_id)
            jpg = self.camera_bridge.capture_snapshot(cam_id, force_fresh=True, allow_probe=True)
            cam = self.camera_bridge.get_camera(cam_id) or {"name": cam_id}
            if jpg:
                self.signals.camera_frame_ready.emit(cam_id, jpg)
                self._sync_cameras_to_esp()
                self.serial_bridge.post_api("/api/cameras", {"action": "view", "id": cam_id})
            else:
                _err_code, err_msg = self.camera_bridge.get_last_error(cam_id)
                full_msg = f"{cam['name']}: {err_msg}"
                self.signals.camera_event_logged.emit({
                    "kind": "PROBE",
                    "cam_name": cam["name"],
                    "summary": full_msg,
                    "probe_result": {"ok": False, "summary": full_msg},
                    "ts": time.strftime("%H:%M:%S"),
                })
                self.signals.toast_requested.emit("warning", full_msg)

        threading.Thread(target=_worker, daemon=True).start()

    def on_close_camera_visor(self):
        self.face_canvas.show_holographic_widget({"type": "NONE"})
        threading.Thread(
            target=lambda: self.serial_bridge.post_api("/api/cameras", {"action": "stop"}),
            daemon=True,
        ).start()

    def on_analyze_camera_vision(self, cam_id: str):
        api_key = self._get_current_api_key()
        self.toast_banner.show_message("info", "Analisando frame da camera com Gemini Vision...")

        def _worker():
            res = self.camera_bridge.analyze_with_gemini_vision(cam_id, api_key)
            if res.get("snapshot"):
                self.signals.camera_frame_ready.emit(cam_id, res["snapshot"])
            if res.get("ok"):
                self.signals.say_requested.emit(res["text"], "pc")
            else:
                self.signals.toast_requested.emit("warning", res.get("text", "Falha ao analisar imagem."))

        threading.Thread(target=_worker, daemon=True).start()

    def on_toggle_sentinel(self, enabled: bool):
        self.camera_bridge.sentinel_enabled = bool(enabled)
        self.serial_bridge.send_cmd(f"CMD:CAM_SENTINEL={'1' if enabled else '0'}")
        self.toast_banner.show_message("info", f"Modo Sentinela {'ativado' if enabled else 'desativado'}.")

    def on_toggle_patrol(self, enabled: bool, interval_s: int):
        self.camera_bridge.patrol_enabled = bool(enabled)
        self.camera_bridge.patrol_interval_s = int(interval_s)
        self.serial_bridge.send_cmd(f"CMD:CAM_PATROL={'1' if enabled else '0'}|{int(interval_s)}")

    def _handle_sentinel_alert_bg(self, cam: dict, jpg: bytes, score: float):
        self.signals.camera_frame_ready.emit(cam["id"], jpg)
        self.serial_bridge.post_api(
            "/api/cameras/event",
            {
                "id": cam["id"],
                "name": cam["name"],
                "summary": f"Movimento detectado ({score:.1f}%)",
                "snapshot_url": self.camera_bridge.get_bridge_snapshot_url(cam["id"]),
            },
        )
        self.mesh_manager.send_squad_sync("cam_alert", {"camera": cam["name"], "score": score})

    def _handle_patrol_switch_bg(self, cam: dict, jpg: bytes):
        self.signals.camera_frame_ready.emit(cam["id"], jpg)
        self.serial_bridge.post_api("/api/cameras", {"action": "view", "id": cam["id"]})

    def on_camera_frame_ready(self, cam_id: str, jpg: bytes):
        cam = self.camera_bridge.get_camera(cam_id) or {"name": cam_id}
        self.cameras_page.set_preview_bytes(jpg)
        badge = "SENTINELA" if self.camera_bridge.sentinel_enabled and cam.get("sentinel") else "AO VIVO"
        self.face_canvas.show_camera_frame(jpg, label=cam["name"], badge=badge, duration_sec=14.0)

    def on_camera_event_logged(self, ev: dict):
        kind = ev.get("kind", "")
        if kind == "SCAN":
            self.cameras_page.btn_scan.setEnabled(True)
            discovered = ev.get("discovered", [])
            self.cameras_page.set_cameras(self.camera_bridge.list_cameras(), discovered=discovered)
            self.toast_banner.show_message("info", f"Busca concluida: {len(discovered)} camera(s) candidata(s) encontrada(s).")
        elif kind == "PROBE":
            self.cameras_page.btn_probe.setEnabled(True)
            self.cameras_page.set_probe_result(ev.get("probe_result", {}))
            return
        self.cameras_page.add_event(ev)
        self.append_log(f"<b>[Camera · {ev.get('cam_name', '')}]</b> {ev.get('summary', '')}", category="Cameras")

    # ==================== NVS & DIAGNOSTICO ====================
    def save_and_provision_nvs(self, ssid: str, pw: str, key: str, city: str):
        if not ENV_PATH.exists():
            ENV_PATH.write_text("", encoding="utf-8")
        set_key(str(ENV_PATH), "WIFI_SSID", ssid)
        set_key(str(ENV_PATH), "WIFI_PASSWORD", pw)
        set_key(str(ENV_PATH), "GEMINI_API_KEY", key)
        set_key(str(ENV_PATH), "DEFAULT_CITY", city)

        self.serial_bridge.provision_nvs(ssid, pw, key, city)
        self.logger.info("system", "provision_nvs", "Credenciais gravadas no .env e enviadas a NVS")
        self.toast_banner.show_message("success", "Credenciais gravadas no .env local e enviadas ao ESP32-S3.")
        self.append_log("Credenciais atualizadas no .env e Flash NVS.", category="Sistema")

    def on_log_level_changed(self, level_name: str):
        self.logger.set_level(level_name)
        self.logger.info("system", "log_level", f"Nivel de log alterado para {level_name}")

    def on_generate_diagnostic(self):
        snapshot = {
            "theme": self.theme_manager.current,
            "serial_status": self.lbl_conn_badge.text(),
            "wifi_ip": self.serial_bridge.wifi_ip,
            "telemetry": dict(self.face_canvas.telemetry),
            "mesh_peers": self.mesh_manager.get_peers(),
            "cameras": self.camera_bridge.list_cameras(include_secrets=False),
            "sentinel_enabled": self.camera_bridge.sentinel_enabled,
            "patrol_enabled": self.camera_bridge.patrol_enabled,
            "updater": {
                "app_version": APP_VERSION,
                "auto_check_on_startup": self.updater.get_auto_check_enabled(),
                "last_update_check": self.updater.get_last_check_utc(),
                "latest_known_version": self._latest_update_result.latest_version if self._latest_update_result else "",
                "skipped_version": self.updater.get_skipped_version(),
            },
        }
        json_path, txt_path = generate_diagnostic_report(snapshot, logger=self.logger)
        msg = f"Relatorio salvo em: {json_path.name} e {txt_path.name} (pasta diagnostics/)."
        self.system_page.set_diagnostic_result(msg)
        self.toast_banner.show_message("success", msg)

    # ==================== AUTO UPDATE ====================
    def on_auto_update_toggled(self, enabled: bool):
        self.updater.set_auto_check_enabled(enabled)
        self.logger.info("updater", "preference", f"Verificacao automatica no startup: {enabled}")

    def on_check_updates(self, silent: bool = False):
        self._update_silent_check = bool(silent)
        self.system_page.set_update_checking()

        def _worker():
            res = self.updater.check_for_updates()
            self.signals.update_check_finished.emit(res)

        threading.Thread(target=_worker, daemon=True).start()

    def on_update_check_finished(self, res: UpdateCheckResult):
        self._latest_update_result = res
        self.system_page.set_update_result(res)

        if res.has_update:
            skipped = self.updater.get_skipped_version()
            if skipped != res.latest_version:
                self.btn_top_update.setText(f"Atualizar v{res.latest_version}")
                self.btn_top_update.setVisible(True)
                self.toast_banner.show_message(
                    "info",
                    f"Nova versao disponivel: v{res.latest_version} (instalada v{res.current_version}). "
                    "Abra 'NVS e Diagnostico' para revisar e atualizar.",
                )
            else:
                self.btn_top_update.setVisible(False)
            return

        self.btn_top_update.setVisible(False)
        if not self._update_silent_check:
            if res.status == "up_to_date":
                self.toast_banner.show_message("success", f"App de Bancada atualizado (v{res.current_version}).")
            elif res.status == "no_releases":
                self.toast_banner.show_message("info", res.error_message or "Nenhuma release publicada no repositorio.")
            else:
                self.toast_banner.show_message("warning", res.error_message or "Falha ao verificar atualizacoes.")

    def on_skip_update(self):
        res = self._latest_update_result
        if res and res.latest_version:
            self.updater.set_skipped_version(res.latest_version)
            self.btn_top_update.setVisible(False)
            self.toast_banner.show_message(
                "info",
                f"Versao v{res.latest_version} marcada como ignorada nos avisos automaticos.",
            )

    def on_open_release_page(self):
        url = (self._latest_update_result.release_url if self._latest_update_result else "") or GITHUB_RELEASES_PAGE
        QDesktopServices.openUrl(QUrl(url))

    def on_cancel_update(self):
        self._update_cancel_event.set()
        self.toast_banner.show_message("info", "Cancelando download da atualizacao...")

    def on_apply_update(self):
        res = self._latest_update_result
        if not res or not res.has_update:
            self.toast_banner.show_message("info", "Nenhuma atualizacao pendente para aplicar.")
            return

        notes_preview = (res.release_notes or "Sem notas informadas.")[:320]
        msg = (
            f"Versao instalada: v{res.current_version}\n"
            f"Nova versao: v{res.latest_version} ({res.tag_name})\n"
            f"Modo de aplicacao: {res.update_mode}\n\n"
            "Dados locais protegidos (.env, cofre DPAPI e logs nao serao sobrescritos).\n"
            "Dependendo do modo, o aplicativo pode encerrar para concluir a substituicao dos arquivos.\n\n"
            f"Notas:\n{notes_preview}"
        )
        dlg = ConfirmDialog(
            "Confirmar atualizacao do App de Bancada",
            msg,
            confirm_text="Baixar e aplicar",
            cancel_text="Agora nao",
            parent=self,
        )
        if dlg.exec() != ConfirmDialog.Accepted:
            return

        self._update_cancel_event.clear()
        self.system_page.set_update_busy(True)

        def _worker():
            try:
                if res.update_mode == "git_source":
                    ok, info = self.updater.apply_git_source_update(
                        on_progress=lambda p, txt: self.signals.update_progress.emit(p, txt)
                    )
                    self.signals.update_apply_finished.emit(ok, info, ok)
                    return

                staged = self.updater.download_and_verify_asset(
                    res,
                    on_progress=lambda p, txt: self.signals.update_progress.emit(p, txt),
                    cancel_event=self._update_cancel_event,
                )
                suffix = staged.suffix.lower()
                if suffix == ".zip":
                    script = self.updater.prepare_zip_apply_script(staged)
                    self._pending_apply_action = ("zip", script)
                    self.signals.update_apply_finished.emit(
                        True,
                        f"Pacote '{staged.name}' validado com sucesso. Pronto para substituir arquivos e reiniciar.",
                        True,
                    )
                elif suffix == ".exe":
                    self._pending_apply_action = ("exe", staged)
                    self.signals.update_apply_finished.emit(
                        True,
                        f"Instalador '{staged.name}' validado via SHA-256. Pronto para iniciar.",
                        True,
                    )
                else:
                    self.signals.update_apply_finished.emit(
                        False,
                        f"Formato de pacote nao suportado para aplicacao automatica: {staged.name}",
                        False,
                    )
            except Exception as exc:
                self.signals.update_apply_finished.emit(False, str(exc), False)

        self._pending_apply_action = None
        threading.Thread(target=_worker, daemon=True).start()

    def on_update_progress(self, percent: int, message: str):
        self.system_page.set_update_progress(percent, message)

    def on_update_apply_finished(self, ok: bool, message: str, needs_restart: bool):
        self.system_page.set_update_busy(False)
        if not ok:
            self.system_page.lbl_update_status.setText(message)
            self.toast_banner.show_message("error", message)
            return

        self.system_page.lbl_update_status.setText(message)
        pending = getattr(self, "_pending_apply_action", None)
        self._pending_apply_action = None

        if pending is not None:
            kind, target = pending
            dlg = ConfirmDialog(
                "Reiniciar para aplicar atualizacao",
                f"{message}\n\nDeseja encerrar o App de Bancada agora para concluir a instalacao?",
                confirm_text="Reiniciar e aplicar",
                cancel_text="Depois",
                parent=self,
            )
            if dlg.exec() == ConfirmDialog.Accepted:
                if kind == "zip":
                    self.updater.launch_detached_apply(target)
                elif kind == "exe":
                    self.updater.launch_verified_installer(target)
                QApplication.quit()
            else:
                self.toast_banner.show_message("info", "Atualizacao em staging mantida; feche quando desejar aplicar.")
            return

        if needs_restart:
            dlg = ConfirmDialog(
                "Atualizacao concluida",
                f"{message}\n\nDeseja fechar o App de Bancada agora para carregar a nova versao?",
                confirm_text="Fechar aplicativo",
                cancel_text="Continuar aberto",
                parent=self,
            )
            if dlg.exec() == ConfirmDialog.Accepted:
                QApplication.quit()
            else:
                self.toast_banner.show_message("success", message)
        else:
            self.toast_banner.show_message("success", message)

    def closeEvent(self, event):
        if self.mic_listener is not None:
            self.mic_listener.stop()
        self.tts_manager.stop()
        self.serial_bridge.stop()
        self.mesh_manager.stop()
        self.camera_bridge.stop()
        self.logger.shutdown()
        super().closeEvent(event)
