import os
import re

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import QSettings
from PySide6.QtWidgets import QApplication, QCheckBox, QComboBox, QLabel, QPushButton

from app.main_window import CiborgueWorkbenchWindow
from app.updater import UpdateCheckResult

_EMOJI_RE = re.compile(
    "["
    "\U0001F300-\U0001FAFF"
    "\U00002600-\U000027BF"
    "]"
)


def _get_app():
    app = QApplication.instance()
    return app if app is not None else QApplication([])


def test_workbench_proposta_a_themes_navigation_and_zero_emojis():
    _get_app()
    win = CiborgueWorkbenchWindow(auto_start_services=False, theme_name="dark")
    try:
        # Presenca discreta da assinatura Cafe e versao oficial
        assert win.lbl_brand_sign.text() == "Café - Sistemas & Softwares"
        assert win.lbl_brand_ver.text() == "Versão 1.0.0"
        assert win.updater.current_version == "1.0.0"

        # Alternancia Light / Dark Theme
        assert win.theme_manager.current == "dark"
        win.toggle_theme()
        assert win.theme_manager.current == "light"
        win.toggle_theme()
        assert win.theme_manager.current == "dark"

        # Navegacao pelas 5 paginas do Rail mantendo palco fixo visivel
        assert win.stack.count() == 5
        for idx in range(5):
            win.select_page(idx)
            assert win.stack.currentIndex() == idx
            assert win.stage_panel is not None

        # Verifica zero emojis nos titulos e widgets principais
        assert not _EMOJI_RE.search(win.windowTitle())
        for cls in (QLabel, QPushButton, QCheckBox):
            for widget in win.findChildren(cls):
                assert not _EMOJI_RE.search(widget.text()), f"Emoji inesperado em widget: {widget.text()!r}"
        for cmb in win.findChildren(QComboBox):
            for i in range(cmb.count()):
                assert not _EMOJI_RE.search(cmb.itemText(i)), f"Emoji inesperado em combo: {cmb.itemText(i)!r}"
    finally:
        win.close()


def test_workbench_updater_ui_integration_dark_light_and_zero_emojis(tmp_path):
    _get_app()
    win = CiborgueWorkbenchWindow(auto_start_services=False, theme_name="dark")
    try:
        win.updater.settings = QSettings(str(tmp_path / "ui_updater.ini"), QSettings.IniFormat)
        win.select_page(4)

        assert win.btn_top_update.isHidden()
        assert win.system_page.btn_apply_update.isHidden()

        win.system_page.chk_auto_update.setChecked(False)
        assert win.updater.get_auto_check_enabled() is False
        win.system_page.chk_auto_update.setChecked(True)
        assert win.updater.get_auto_check_enabled() is True

        fake_update = UpdateCheckResult(
            status="update_available",
            current_version="2.4.0",
            latest_version="2.5.0",
            tag_name="bancada-v2.5.0",
            channel="workbench",
            release_name="Bancada v2.5.0",
            release_notes="- Novo auto update hibrido com SHA-256\n- Ajustes na interface",
            update_mode="package_asset",
            asset_name="ciborgue-bancada-v2.5.0.zip",
            asset_url="https://github.com/sAlly-19/ciborgue-esp32/releases/download/bancada-v2.5.0/ciborgue-bancada-v2.5.0.zip",
            expected_sha256="a" * 64,
            compatibility_note="Pacote oficial Windows com verificacao SHA-256 obrigatoria.",
        )
        win.on_update_check_finished(fake_update)

        assert not win.btn_top_update.isHidden()
        assert "2.5.0" in win.btn_top_update.text()
        assert not win.system_page.btn_apply_update.isHidden()
        assert not win.system_page.btn_skip_update.isHidden()
        assert not win.system_page.txt_release_notes.isHidden()

        # Alterna para Tema Claro mantendo todos os widgets intactos
        win.toggle_theme()
        assert win.theme_manager.current == "light"

        # Garante zero emojis nos novos controles
        for cls in (QLabel, QPushButton, QCheckBox):
            for widget in win.findChildren(cls):
                assert not _EMOJI_RE.search(widget.text()), f"Emoji inesperado em widget: {widget.text()!r}"
    finally:
        win.close()
