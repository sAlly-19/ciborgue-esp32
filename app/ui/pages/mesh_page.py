from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QListWidgetItem,
    QPushButton,
    QSizePolicy,
    QVBoxLayout,
    QWidget,
)


class MeshPage(QWidget):
    """Módulo Multi-Ciborgue LAN: descoberta, chave de grupo e todas as 5 interações."""

    def __init__(
        self,
        on_discover,
        on_toggle_virtual,
        on_save_mesh_config,
        on_send_emotion,
        on_send_intercom,
        on_squad_sync,
        on_start_dialog,
        on_send_choreo,
        initial_mesh_key: str = "",
        parent=None,
    ):
        super().__init__(parent)
        self._on_discover = on_discover
        self._on_save_mesh_config = on_save_mesh_config
        self._on_send_emotion = on_send_emotion
        self._on_send_intercom = on_send_intercom
        self._on_squad_sync = on_squad_sync
        self._on_start_dialog = on_start_dialog
        self._on_send_choreo = on_send_choreo

        root = QVBoxLayout(self)
        root.setContentsMargins(0, 0, 0, 0)
        root.setSpacing(10)

        card = QFrame()
        card.setProperty("surface", "card")
        lay = QVBoxLayout(card)
        lay.setContentsMargins(14, 14, 14, 14)
        lay.setSpacing(10)

        hdr = QHBoxLayout()
        tbox = QVBoxLayout()
        tbox.setSpacing(2)
        lbl_title = QLabel("Rede Multi-Ciborgue na LAN (UDP 4211 + HMAC)")
        lbl_title.setProperty("role", "title")
        lbl_title.setWordWrap(True)
        lbl_sub = QLabel("Conecte múltiplos Ciborgues no Wi-Fi ou ative o Nó Virtual para testes.")
        lbl_sub.setProperty("role", "subtitle")
        lbl_sub.setWordWrap(True)
        tbox.addWidget(lbl_title)
        tbox.addWidget(lbl_sub)
        hdr.addLayout(tbox, stretch=1)

        self.chk_virtual = QCheckBox("Nó Virtual de Teste")
        self.chk_virtual.toggled.connect(on_toggle_virtual)
        hdr.addWidget(self.chk_virtual)

        btn_scan = QPushButton("Buscar na LAN")
        btn_scan.setProperty("variant", "primary")
        btn_scan.clicked.connect(on_discover)
        hdr.addWidget(btn_scan)
        lay.addLayout(hdr)

        # Identidade e Chave opcional (compacto, sem esticar verticalmente)
        id_box = QFrame()
        id_box.setProperty("surface", "elevated")
        id_box.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Maximum)
        id_grid = QGridLayout(id_box)
        id_grid.setContentsMargins(10, 10, 10, 10)
        id_grid.setSpacing(8)
        id_grid.setColumnStretch(1, 1)

        id_grid.addWidget(QLabel("Nome / Cômodo:"), 0, 0)
        self.inp_device_name = QLineEdit("Ciborgue-Escritório")
        id_grid.addWidget(self.inp_device_name, 0, 1)

        btn_save_cfg = QPushButton("Aplicar Identidade")
        btn_save_cfg.clicked.connect(self._emit_save_cfg)
        id_grid.addWidget(btn_save_cfg, 0, 2)

        id_grid.addWidget(QLabel("Chave Grupo LAN:"), 1, 0)
        self.inp_mesh_key = QLineEdit(initial_mesh_key)
        self.inp_mesh_key.setEchoMode(QLineEdit.Password)
        self.inp_mesh_key.setPlaceholderText("Opcional: deixe vazio para rede LAN aberta")
        id_grid.addWidget(self.inp_mesh_key, 1, 1, 1, 2)
        lay.addWidget(id_box)

        # Lista de Peers com altura flexivel
        self.list_peers = QListWidget()
        self.list_peers.setMinimumHeight(110)
        lay.addWidget(self.list_peers, stretch=1)

        # Grid com as 5 Interacoes (altura ajusta ao conteudo sem buracos)
        actions_box = QFrame()
        actions_box.setProperty("surface", "elevated")
        actions_box.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Maximum)
        ag = QGridLayout(actions_box)
        ag.setContentsMargins(12, 10, 12, 10)
        ag.setSpacing(8)
        ag.setColumnStretch(1, 1)
        ag.setColumnStretch(2, 1)
        ag.setColumnStretch(3, 1)

        ag.addWidget(QLabel("Alvo:"), 0, 0)
        self.cmb_target = QComboBox()
        self.cmb_target.addItem("Todos os Ciborgues (*)", "*")
        ag.addWidget(self.cmb_target, 0, 1, 1, 3)

        # 1. Contagio Emocional
        ag.addWidget(QLabel("1. Contágio Emocional:"), 1, 0)
        self.cmb_pulse_emo = QComboBox()
        for label, code in (("Feliz", "HAPPY"), ("Curioso", "CURIOUS"), ("Surpreso", "SURPRISED"), ("Apaixonado", "LOVE"), ("Alerta", "ANGRY")):
            self.cmb_pulse_emo.addItem(label, code)
        ag.addWidget(self.cmb_pulse_emo, 1, 1)
        btn_pulse = QPushButton("Enviar Reação em Cadeia")
        btn_pulse.clicked.connect(lambda: self._on_send_emotion(self.cmb_pulse_emo.currentData(), self.cmb_target.currentData() or "*"))
        ag.addWidget(btn_pulse, 1, 2, 1, 2)

        # 2. Intercomunicador
        ag.addWidget(QLabel("2. Intercomunicador:"), 2, 0)
        self.inp_intercom = QLineEdit()
        self.inp_intercom.setPlaceholderText("Ex: O café ficou pronto, venha para a cozinha.")
        ag.addWidget(self.inp_intercom, 2, 1, 1, 2)
        btn_intercom = QPushButton("Enviar Recado")
        btn_intercom.setProperty("variant", "primary")
        btn_intercom.clicked.connect(self._emit_intercom)
        ag.addWidget(btn_intercom, 2, 3)

        # 3. Rotina em Squad
        ag.addWidget(QLabel("3. Rotina em Squad:"), 3, 0)
        btn_sq_pomo = QPushButton("Pomodoro Grupo")
        btn_sq_pomo.clicked.connect(lambda: self._on_squad_sync("pomo_start", {"focus": 25, "break": 5}, self.cmb_target.currentData() or "*"))
        btn_sq_alarm = QPushButton("Silenciar Alarmes")
        btn_sq_alarm.clicked.connect(lambda: self._on_squad_sync("alarm_stop", {}, self.cmb_target.currentData() or "*"))
        btn_sq_alert = QPushButton("Testar Alerta LAN")
        btn_sq_alert.clicked.connect(lambda: self._on_squad_sync("cam_alert", {"summary": "Alerta sincronizado pela Bancada"}, self.cmb_target.currentData() or "*"))
        ag.addWidget(btn_sq_pomo, 3, 1)
        ag.addWidget(btn_sq_alarm, 3, 2)
        ag.addWidget(btn_sq_alert, 3, 3)

        # 4. Dialogo Autonomo Curto
        ag.addWidget(QLabel("4. Diálogo Curto (máx. 4):"), 4, 0)
        self.inp_topic = QLineEdit("como está o clima e as tarefas de hoje")
        ag.addWidget(self.inp_topic, 4, 1, 1, 2)
        btn_dialog = QPushButton("Iniciar Diálogo")
        btn_dialog.clicked.connect(lambda: self._on_start_dialog(self.inp_topic.text(), self.cmb_target.currentData() or "*"))
        ag.addWidget(btn_dialog, 4, 3)

        # 5. Coreografia e Mini-Jogo
        ag.addWidget(QLabel("5. Show e Mini-Jogo:"), 5, 0)
        btn_wave = QPushButton("Onda RGB")
        btn_wave.clicked.connect(lambda: self._on_send_choreo("wave_rgb", self.cmb_target.currentData() or "*"))
        btn_eye = QPushButton("Olhar Entre Telas")
        btn_eye.clicked.connect(lambda: self._on_send_choreo("eye_pass", self.cmb_target.currentData() or "*"))
        btn_rps = QPushButton("Pedra-Papel-Tesoura")
        btn_rps.clicked.connect(lambda: self._on_send_choreo("rps_game", self.cmb_target.currentData() or "*"))
        ag.addWidget(btn_wave, 5, 1)
        ag.addWidget(btn_eye, 5, 2)
        ag.addWidget(btn_rps, 5, 3)

        lay.addWidget(actions_box)

        self.lbl_mesh_log = QLabel("Nenhum evento Multi-Ciborgue registrado ainda.")
        self.lbl_mesh_log.setProperty("role", "muted")
        self.lbl_mesh_log.setWordWrap(True)
        lay.addWidget(self.lbl_mesh_log)

        root.addWidget(card)

    def _emit_save_cfg(self):
        self._on_save_mesh_config(self.inp_device_name.text().strip(), self.inp_mesh_key.text().strip())

    def _emit_intercom(self):
        msg = self.inp_intercom.text().strip()
        if msg:
            self.inp_intercom.clear()
            self._on_send_intercom(msg, self.cmb_target.currentData() or "*")

    def update_peers(self, peers: list[dict]):
        self.list_peers.clear()
        prev_target = self.cmb_target.currentData() or "*"
        self.cmb_target.clear()
        self.cmb_target.addItem("Todos os Ciborgues (*)", "*")

        if not peers:
            self.list_peers.addItem("Nenhum colega encontrado na LAN. Clique em 'Buscar na LAN' ou ative o Nó Virtual.")
            return

        for p in peers:
            pid = p.get("id", "peer")
            name = p.get("name", pid)
            ip = p.get("ip", "")
            room = p.get("room", "LAN")
            emo = p.get("emotion", "NEUTRAL")
            kind = "VIRTUAL" if p.get("virtual") else "LAN"
            it = QListWidgetItem(f"[{kind}] {name} ({room}) · {ip} · Expressão: {emo}")
            it.setData(Qt.UserRole, pid)
            self.list_peers.addItem(it)
            self.cmb_target.addItem(f"{name} ({ip})", pid)

        idx = self.cmb_target.findData(prev_target)
        if idx >= 0:
            self.cmb_target.setCurrentIndex(idx)

    def set_status_text(self, text: str):
        self.lbl_mesh_log.setText(text)
