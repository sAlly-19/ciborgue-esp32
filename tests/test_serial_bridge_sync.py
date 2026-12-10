import os
from unittest.mock import MagicMock, patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtWidgets import QApplication, QPushButton

from app.main_window import CiborgueWorkbenchWindow
from app.serial_bridge import SerialBridgeManager
from app.signals import BridgeSignals
from app.ui.pages.assistant_page import AssistantPage


def _get_app():
    app = QApplication.instance()
    return app if app is not None else QApplication([])


def test_serial_bridge_usb_telemetry_populates_device_wifi_ip_for_post_api():
    signals = BridgeSignals()
    bridge = SerialBridgeManager(signals)
    assert bridge.wifi_ip is None
    assert bridge.device_wifi_ip is None

    bridge._handle_line('EVT:TELEMETRY={"wifi_ok":true,"ip":"192.168.1.48","heap_kb":210}')
    assert bridge.device_wifi_ip == "192.168.1.48"

    mock_resp = MagicMock()
    mock_resp.status_code = 200
    mock_resp.json.return_value = {"ok": True, "peers": []}

    with patch.object(bridge.http_session, "post", return_value=mock_resp) as mock_post:
        res = bridge.post_api("/api/mesh", {"action": "discover"})

    assert res == {"ok": True, "peers": []}
    mock_post.assert_called_once()
    assert mock_post.call_args[0][0] == "http://192.168.1.48/api/mesh"

    bridge._handle_line('EVT:TELEMETRY={"wifi_ok":false,"ip":"0.0.0.0"}')
    assert bridge.device_wifi_ip is None


def test_serial_bridge_apply_wifi_status_forwards_pomodoro_phase_and_total():
    signals = BridgeSignals()
    bridge = SerialBridgeManager(signals)
    received = []
    signals.pomodoro_updated.connect(received.append)

    bridge._apply_wifi_status_dict(
        {
            "pomo_active": True,
            "pomo_phase": "BREAK",
            "pomo_rem_s": 240,
            "pomo_total_s": 300,
            "pomo_goal": "Revisao C++",
        },
        speak_on_new_reply=False,
    )

    assert len(received) == 1
    assert received[0] == {
        "active": True,
        "phase": "BREAK",
        "rem_s": 240,
        "total_s": 300,
        "goal": "Revisao C++",
    }


def test_tasks_card_buttons_emit_cmd_tasks_card():
    _get_app()
    sent_assistant = []
    triggered = []
    page = AssistantPage(
        send_serial_fn=sent_assistant.append,
        trigger_widget_fn=triggered.append,
    )
    try:
        btn_view = next(b for b in page.findChildren(QPushButton) if b.text() == "Ver Card no Visor")
        btn_view.click()
        assert "CMD:TASKS_CARD" in sent_assistant
        assert {"type": "TASKS"} in triggered
    finally:
        page.close()

    win = CiborgueWorkbenchWindow(auto_start_services=False, theme_name="dark")
    try:
        with patch.object(win.serial_bridge, "send_cmd") as mock_send:
            btn_stage_tasks = next(
                b for b in win.stage_panel.findChildren(QPushButton) if b.text() == "Tarefas"
            )
            btn_stage_tasks.click()
            mock_send.assert_called_with("CMD:TASKS_CARD")
    finally:
        win.close()


def test_workbench_skips_duplicate_pc_tts_when_physical_audio_enabled():
    _get_app()
    win = CiborgueWorkbenchWindow(auto_start_services=False, theme_name="dark")
    try:
        with patch.object(win.tts_manager, "enqueue") as mock_tts:
            win.face_canvas.telemetry["sfx_physical"] = True
            win.on_say_requested("Fala nativa no ESP32")
            mock_tts.assert_not_called()

            win.face_canvas.telemetry["sfx_physical"] = False
            win.on_say_requested("Fala na bancada PC")
            mock_tts.assert_called_once_with("Fala na bancada PC")
    finally:
        win.close()
