from __future__ import annotations

import os
from PySide6.QtCore import Qt
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QProgressBar,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QTextEdit,
    QVBoxLayout,
    QWidget,
)

from app.config import APP_VERSION
from app.updater import UpdateCheckResult


class SystemPage(QWidget):
    """Modulo de Atualizacoes, Provisionamento NVS, Preferencias e Diagnostico."""

    def __init__(
        self,
        on_save_nvs,
        on_toggle_theme,
        on_log_level_changed,
        on_generate_diagnostic,
        on_check_updates=None,
        on_apply_update=None,
        on_cancel_update=None,
        on_skip_update=None,
        on_open_release_page=None,
        on_auto_update_toggled=None,
        initial_theme: str = "dark",
        initial_log_level: str = "INFO",
        initial_auto_update: bool = True,
        parent=None,
    ):
        super().__init__(parent)
        self._on_save_nvs = on_save_nvs
        self._on_check_updates = on_check_updates or (lambda: None)
        self._on_apply_update = on_apply_update or (lambda: None)
        self._on_cancel_update = on_cancel_update or (lambda: None)
        self._on_skip_update = on_skip_update or (lambda: None)
        self._on_open_release_page = on_open_release_page or (lambda: None)
        self._on_auto_update_toggled = on_auto_update_toggled or (lambda _v: None)

        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.setSpacing(0)

        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.NoFrame)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        outer.addWidget(scroll)

        container = QWidget()
        scroll.setWidget(container)

        root = QVBoxLayout(container)
        root.setContentsMargins(0, 0, 4, 4)
        root.setSpacing(10)

        # Card 1: Atualizacoes do App de Bancada
        upd_card = QFrame()
        upd_card.setProperty("surface", "card")
        upd_card.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Maximum)
        ul = QVBoxLayout(upd_card)
        ul.setContentsMargins(14, 14, 14, 14)
        ul.setSpacing(8)

        upd_header = QHBoxLayout()
        lbl_upd_title = QLabel("Atualizações do App de Bancada")
        lbl_upd_title.setProperty("role", "title")
        upd_header.addWidget(lbl_upd_title)

        self.lbl_update_badge = QLabel("Aguardando verificação")
        self.lbl_update_badge.setProperty("role", "badge")
        upd_header.addWidget(self.lbl_update_badge)
        upd_header.addStretch(1)
        ul.addLayout(upd_header)

        self.lbl_update_version = QLabel(f"Versão instalada: v{APP_VERSION}")
        self.lbl_update_version.setProperty("role", "muted")
        self.lbl_update_version.setWordWrap(True)
        ul.addWidget(self.lbl_update_version)

        self.lbl_update_status = QLabel(
            "Fonte oficial: GitHub Releases (sAlly-19/ciborgue-esp32) com validação HTTPS e SHA-256."
        )
        self.lbl_update_status.setProperty("role", "subtitle")
        self.lbl_update_status.setWordWrap(True)
        ul.addWidget(self.lbl_update_status)

        self.lbl_update_compat = QLabel("")
        self.lbl_update_compat.setProperty("role", "muted")
        self.lbl_update_compat.setWordWrap(True)
        self.lbl_update_compat.setVisible(False)
        ul.addWidget(self.lbl_update_compat)

        self.txt_release_notes = QTextEdit()
        self.txt_release_notes.setReadOnly(True)
        self.txt_release_notes.setMaximumHeight(105)
        self.txt_release_notes.setVisible(False)
        ul.addWidget(self.txt_release_notes)

        self.bar_update_progress = QProgressBar()
        self.bar_update_progress.setRange(0, 100)
        self.bar_update_progress.setValue(0)
        self.bar_update_progress.setVisible(False)
        ul.addWidget(self.bar_update_progress)

        self.chk_auto_update = QCheckBox("Verificar atualizações automaticamente ao iniciar")
        self.chk_auto_update.setChecked(bool(initial_auto_update))
        self.chk_auto_update.toggled.connect(self._on_auto_update_toggled)
        ul.addWidget(self.chk_auto_update)

        upd_controls = QGridLayout()
        upd_controls.setHorizontalSpacing(8)
        upd_controls.setVerticalSpacing(6)

        self.btn_check_update = QPushButton("Verificar agora")
        self.btn_check_update.clicked.connect(self._on_check_updates)
        upd_controls.addWidget(self.btn_check_update, 0, 0)

        self.btn_apply_update = QPushButton("Baixar e aplicar")
        self.btn_apply_update.setProperty("variant", "primary")
        self.btn_apply_update.setVisible(False)
        self.btn_apply_update.clicked.connect(self._on_apply_update)
        upd_controls.addWidget(self.btn_apply_update, 0, 1)

        self.btn_skip_update = QPushButton("Ignorar versão")
        self.btn_skip_update.setVisible(False)
        self.btn_skip_update.clicked.connect(self._on_skip_update)
        upd_controls.addWidget(self.btn_skip_update, 0, 2)

        self.btn_open_release = QPushButton("Abrir no GitHub")
        self.btn_open_release.clicked.connect(self._on_open_release_page)
        upd_controls.addWidget(self.btn_open_release, 1, 0)

        self.btn_cancel_update = QPushButton("Cancelar")
        self.btn_cancel_update.setProperty("variant", "danger")
        self.btn_cancel_update.setVisible(False)
        self.btn_cancel_update.clicked.connect(self._on_cancel_update)
        upd_controls.addWidget(self.btn_cancel_update, 1, 1)
        upd_controls.setColumnStretch(3, 1)

        ul.addLayout(upd_controls)
        root.addWidget(upd_card)

        # Card 2: Provisionamento .env e NVS
        nvs_card = QFrame()
        nvs_card.setProperty("surface", "card")
        nvs_card.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Maximum)
        ng = QGridLayout(nvs_card)
        ng.setContentsMargins(14, 14, 14, 14)
        ng.setSpacing(8)

        lbl_nvs = QLabel("Provisionamento (.env + Flash NVS do ESP32-S3)")
        lbl_nvs.setProperty("role", "title")
        ng.addWidget(lbl_nvs, 0, 0, 1, 4)

        ng.addWidget(QLabel("SSID Wi-Fi:"), 1, 0)
        self.inp_ssid = QLineEdit(os.getenv("WIFI_SSID", ""))
        self.inp_ssid.setMinimumWidth(80)
        ng.addWidget(self.inp_ssid, 1, 1)

        ng.addWidget(QLabel("Senha Wi-Fi:"), 1, 2)
        self.inp_pass = QLineEdit(os.getenv("WIFI_PASSWORD", ""))
        self.inp_pass.setMinimumWidth(80)
        self.inp_pass.setEchoMode(QLineEdit.Password)
        ng.addWidget(self.inp_pass, 1, 3)

        ng.addWidget(QLabel("Gemini API Key:"), 2, 0)
        self.inp_key = QLineEdit(os.getenv("GEMINI_API_KEY", ""))
        self.inp_key.setMinimumWidth(80)
        self.inp_key.setEchoMode(QLineEdit.Password)
        ng.addWidget(self.inp_key, 2, 1)

        ng.addWidget(QLabel("Cidade Padrão:"), 2, 2)
        self.inp_city = QLineEdit(os.getenv("DEFAULT_CITY", "Sao Paulo"))
        self.inp_city.setMinimumWidth(80)
        ng.addWidget(self.inp_city, 2, 3)

        ng.setColumnStretch(1, 1)
        ng.setColumnStretch(3, 1)

        btn_save = QPushButton("Gravar no .env e na Flash NVS")
        btn_save.setProperty("variant", "primary")
        btn_save.clicked.connect(self._emit_save)
        ng.addWidget(btn_save, 3, 1, 1, 3, Qt.AlignRight)

        root.addWidget(nvs_card)

        # Card 3: Preferencias & Diagnostico
        diag_card = QFrame()
        diag_card.setProperty("surface", "card")
        diag_card.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Maximum)
        dl = QVBoxLayout(diag_card)
        dl.setContentsMargins(14, 14, 14, 14)
        dl.setSpacing(10)

        lbl_diag = QLabel("Preferências da Interface, Bridge e Relatório de Diagnóstico")
        lbl_diag.setProperty("role", "title")
        dl.addWidget(lbl_diag)

        row_pref = QHBoxLayout()
        row_pref.addWidget(QLabel("Tema:"))
        self.btn_theme = QPushButton(
            "Alternar para Tema Claro" if initial_theme == "dark" else "Alternar para Tema Escuro"
        )
        self.btn_theme.clicked.connect(on_toggle_theme)
        row_pref.addWidget(self.btn_theme)

        row_pref.addWidget(QLabel("Nível de Log:"))
        self.cmb_log_level = QComboBox()
        self.cmb_log_level.addItems(["INFO", "DEBUG"])
        self.cmb_log_level.setCurrentText(initial_log_level)
        self.cmb_log_level.currentTextChanged.connect(on_log_level_changed)
        row_pref.addWidget(self.cmb_log_level)
        row_pref.addStretch(1)
        dl.addLayout(row_pref)

        self.lbl_bridge_info = QLabel("Bridge HTTP de Câmeras: inicializando...")
        self.lbl_bridge_info.setProperty("role", "subtitle")
        dl.addWidget(self.lbl_bridge_info)

        row_diag = QHBoxLayout()
        btn_diag = QPushButton("Gerar Relatório de Diagnóstico (JSON + TXT)")
        btn_diag.setProperty("variant", "primary")
        btn_diag.clicked.connect(on_generate_diagnostic)
        row_diag.addWidget(btn_diag)
        row_diag.addStretch(1)
        dl.addLayout(row_diag)

        self.lbl_diag_result = QLabel(
            "O pacote de diagnóstico remove chaves, tokens e senhas antes de gravar em disco."
        )
        self.lbl_diag_result.setProperty("role", "muted")
        self.lbl_diag_result.setWordWrap(True)
        dl.addWidget(self.lbl_diag_result)

        root.addWidget(diag_card)
        root.addStretch(1)

    def _emit_save(self):
        self._on_save_nvs(
            self.inp_ssid.text().strip(),
            self.inp_pass.text().strip(),
            self.inp_key.text().strip(),
            self.inp_city.text().strip() or "Sao Paulo",
        )

    def sync_theme_button(self, theme_name: str):
        self.btn_theme.setText("Alternar para Tema Claro" if theme_name == "dark" else "Alternar para Tema Escuro")

    def set_bridge_info(self, port: int, cameras_count: int):
        self.lbl_bridge_info.setText(f"Bridge HTTP Local ativa na porta {port} ({cameras_count} câmera(s) cadastrada(s)).")

    def set_diagnostic_result(self, text: str):
        self.lbl_diag_result.setText(text)

    def set_update_checking(self):
        self.btn_check_update.setEnabled(False)
        self.lbl_update_badge.setText("Verificando...")
        self.lbl_update_status.setText("Consultando releases oficiais no GitHub (HTTPS)...")

    def set_update_busy(self, busy: bool):
        self.btn_check_update.setEnabled(not busy)
        self.btn_apply_update.setEnabled(not busy)
        self.btn_skip_update.setEnabled(not busy)
        self.btn_cancel_update.setVisible(busy)
        self.bar_update_progress.setVisible(busy)
        if not busy:
            self.bar_update_progress.setValue(0)

    def set_update_progress(self, percent: int, message: str):
        self.bar_update_progress.setVisible(True)
        self.bar_update_progress.setValue(max(0, min(100, int(percent))))
        if message:
            self.lbl_update_status.setText(message)

    def set_update_result(self, res: UpdateCheckResult):
        self.btn_check_update.setEnabled(True)
        self.btn_cancel_update.setVisible(False)
        self.bar_update_progress.setVisible(False)

        if res.status == "update_available":
            self.lbl_update_version.setText(f"Instalada: v{res.current_version}  |  Disponível: v{res.latest_version}")
            self.lbl_update_badge.setText(f"Nova versão v{res.latest_version}")
            mode_labels = {
                "package_asset": f"Pacote oficial verificado ({res.asset_name})",
                "git_source": "Atualização segura via Git (--ff-only)",
                "source_zip": "Pacote oficial de código-fonte da tag",
                "manual_only": "Disponível para instalação manual no GitHub",
            }
            self.lbl_update_status.setText(
                f"{res.release_name or res.tag_name} — {mode_labels.get(res.update_mode, res.update_mode)}."
            )
            self.lbl_update_compat.setText(res.compatibility_note)
            self.lbl_update_compat.setVisible(bool(res.compatibility_note))

            notes = res.release_notes or "Sem notas de versão informadas na release."
            self.txt_release_notes.setPlainText(notes)
            self.txt_release_notes.setVisible(True)

            can_apply = res.update_mode in ("package_asset", "git_source", "source_zip")
            self.btn_apply_update.setVisible(can_apply)
            self.btn_apply_update.setEnabled(can_apply)
            self.btn_skip_update.setVisible(True)
            self.btn_skip_update.setEnabled(True)
            return

        self.btn_apply_update.setVisible(False)
        self.btn_skip_update.setVisible(False)
        self.txt_release_notes.setVisible(False)
        self.lbl_update_compat.setVisible(False)
        self.lbl_update_version.setText(f"Versão instalada: v{res.current_version}")

        if res.status == "up_to_date":
            self.lbl_update_badge.setText("Atualizado")
            self.lbl_update_status.setText(
                f"Você já está na versão mais recente (v{res.latest_version} / {res.tag_name})."
            )
        elif res.status == "no_releases":
            self.lbl_update_badge.setText("Sem releases")
            self.lbl_update_status.setText(
                res.error_message or "Nenhuma release estável publicada no repositório até o momento."
            )
        else:
            self.lbl_update_badge.setText("Erro na verificação")
            self.lbl_update_status.setText(res.error_message or "Falha ao verificar atualizações.")
