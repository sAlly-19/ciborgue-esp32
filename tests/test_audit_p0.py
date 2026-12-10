import os
from unittest.mock import MagicMock, patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtWidgets import QApplication

from app.main_window import CiborgueWorkbenchWindow
from app.pc_controller import PcController
from app.serial_bridge import SerialBridgeManager
from app.signals import BridgeSignals


def _get_app():
    app = QApplication.instance()
    return app if app is not None else QApplication([])


def test_p0_01_say_routing_device_and_pc_origins(monkeypatch):
    _get_app()
    monkeypatch.setenv("CIBORGUE_AUDIO_OUTPUT", "device")
    win = CiborgueWorkbenchWindow(auto_start_services=False, theme_name="dark")
    try:
        win.face_canvas.telemetry["sfx_physical"] = True
        win.serial_bridge.wifi_ip = "192.168.1.226"

        with patch.object(win.tts_manager, "enqueue") as mock_tts, patch.object(
            win.serial_bridge, "send_cmd"
        ) as mock_cmd:
            # 1. Fala originada no ESP32 nao duplica no PC nem reenvia CMD:SAY
            win.on_say_requested("Resposta do robo", "device")
            mock_tts.assert_not_called()
            mock_cmd.assert_not_called()

            # 2. Fala originada no PC (camera/diagnostico) roteia para o ESP32 via CMD:SAY=
            win.on_say_requested("CPU em 15 por cento", "pc")
            mock_tts.assert_not_called()
            mock_cmd.assert_called_once_with("CMD:SAY=CPU em 15 por cento")
    finally:
        win.close()


def test_p0_02_serial_bridge_captures_device_token_and_sets_bearer_header():
    signals = BridgeSignals()
    bridge = SerialBridgeManager(signals)
    with patch.object(bridge.secure_store, "set_device_token") as mock_save:
        bridge._handle_line("EVT:DEVICE_TOKEN=0123456789abcdef0123456789abcdef")
    assert bridge.device_token == "0123456789abcdef0123456789abcdef"
    assert bridge.http_session.headers.get("Authorization") == "Bearer 0123456789abcdef0123456789abcdef"
    mock_save.assert_called_once_with("0123456789abcdef0123456789abcdef")


def test_p0_03_pc_controller_blocks_shell_injection_and_bad_urls():
    signals = BridgeSignals()
    logs = []
    signals.log_message.connect(logs.append)
    ctrl = PcController(signals)

    with patch("app.pc_controller.subprocess.Popen") as mock_popen, patch(
        "app.pc_controller.os.startfile", create=True
    ) as mock_startfile, patch("app.pc_controller.webbrowser.open") as mock_web:
        # Injeção de shell deve ser bloqueada sem chamar Popen
        ctrl._run_action({"action": "open_app", "param": "calc & shutdown /s"})
        mock_popen.assert_not_called()
        mock_startfile.assert_not_called()

        # App conhecido usa shell=False
        ctrl._run_action({"action": "open_app", "param": "calculadora"})
        mock_popen.assert_called_once()
        assert mock_popen.call_args.kwargs.get("shell") is False

        # URL com scheme proibido (file://) deve ser bloqueada
        ctrl._run_action({"action": "open_url", "param": "file:///C:/Windows/System32/calc.exe"})
        mock_web.assert_not_called()

        # URL https valida funciona
        ctrl._run_action({"action": "open_url", "param": "https://example.com"})
        mock_web.assert_called_once_with("https://example.com")


def test_p0_04_serial_bridge_handles_async_202_chat_and_polls_result():
    signals = BridgeSignals()
    bridge = SerialBridgeManager(signals)
    spoken = []
    signals.say_requested.connect(lambda text, origin: spoken.append((text, origin)))

    post_202 = MagicMock()
    post_202.status_code = 202
    post_202.json.return_value = {"ok": True, "job_id": "7", "status": "pending"}

    poll_pending = MagicMock()
    poll_pending.status_code = 200
    poll_pending.json.return_value = {"ok": True, "job_id": "7", "status": "pending"}

    poll_done = MagicMock()
    poll_done.status_code = 200
    poll_done.json.return_value = {
        "ok": True,
        "job_id": "7",
        "status": "done",
        "reply": "Tudo certo por aqui!",
        "emotion": "HAPPY",
    }

    with patch.object(bridge.http_session, "post", return_value=post_202), patch.object(
        bridge.http_session, "get", side_effect=[poll_pending, poll_done]
    ), patch.object(bridge, "_sync_wifi_tasks_and_memories"):
        bridge._send_wifi_cmd_async("192.168.1.226", "MIC:oi")

    assert spoken == [("Tudo certo por aqui!", "device")]
