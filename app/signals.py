from PySide6.QtCore import QObject, Signal


class BridgeSignals(QObject):
    """Barramento central de sinais Qt para comunicação segura entre threads e GUI."""
    state_changed = Signal(str)
    emotion_changed = Signal(str)
    led_changed = Signal(int, int, int, str)
    say_requested = Signal(str)             # Disparado quando o ESP32 envia EVT:SAY=<texto>
    speech_playback_started = Signal(str)   # Disparado no exato ms em que o áudio começa a sair no alto-falante
    telemetry_received = Signal(dict)
    log_message = Signal(str)
    serial_status = Signal(bool, str)
    mic_level_changed = Signal(int)
    conv_window_changed = Signal(float)
    audio_lipsync_frame = Signal(float, float)  # (amplitude 0..1, zcr 0..1)

    # Novos sinais modulares (Memórias NVS, Tarefas, Pomodoro, Mini-Widgets, PC Control e Carinho)
    memories_updated = Signal(list)
    tasks_updated = Signal(list)
    pomodoro_updated = Signal(dict)
    widget_triggered = Signal(dict)
    pc_action_requested = Signal(dict)
    pet_triggered = Signal()
    alarms_updated = Signal(list)
    personality_updated = Signal(dict)
    desk_clock_changed = Signal(bool)
    timer_updated = Signal(dict)

    # Multi-Ciborgue LAN, Cameras Wi-Fi e Toasts de interface
    mesh_peers_updated = Signal(list)
    intercom_received = Signal(dict)
    camera_frame_ready = Signal(str, bytes)
    camera_event_logged = Signal(dict)
    toast_requested = Signal(str, str)  # (level, message)

    # Auto Update do App de Bancada
    update_check_finished = Signal(object)
    update_progress = Signal(int, str)
    update_apply_finished = Signal(bool, str, bool)
