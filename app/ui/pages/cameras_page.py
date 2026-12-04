from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtGui import QImage, QPixmap
from PySide6.QtWidgets import (
    QCheckBox,
    QFormLayout,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QListWidgetItem,
    QPushButton,
    QSizePolicy,
    QSpinBox,
    QVBoxLayout,
    QWidget,
)


class CamerasPage(QWidget):
    """Módulo Câmeras de Segurança Wi-Fi: descoberta ONVIF/LAN, Teste de Protocolo, Olho Mágico, Vision, Sentinela e Ronda."""

    def __init__(
        self,
        on_scan_network,
        on_probe_protocol,
        on_save_camera,
        on_remove_camera,
        on_send_to_visor,
        on_close_visor,
        on_analyze_vision,
        on_toggle_sentinel,
        on_toggle_patrol,
        on_add_local_source=None,
        parent=None,
    ):
        super().__init__(parent)
        self._on_probe_protocol = on_probe_protocol
        self._on_save_camera = on_save_camera
        self._on_remove_camera = on_remove_camera
        self._on_send_to_visor = on_send_to_visor
        self._on_close_visor = on_close_visor
        self._on_analyze_vision = on_analyze_vision
        self._on_toggle_sentinel = on_toggle_sentinel
        self._on_toggle_patrol = on_toggle_patrol
        self._on_add_local_source = on_add_local_source or (lambda: None)

        self._selected_id = ""
        self._discovered: list[dict] = []
        self._cameras: list[dict] = []
        self._last_mode = "ESP32_DIRECT_JPEG"
        self._last_resolved_url = ""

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
        lbl_title = QLabel("Câmeras de Segurança Wi-Fi (Híbrido)")
        lbl_title.setProperty("role", "title")
        lbl_title.setWordWrap(True)
        lbl_sub = QLabel("Descoberta ONVIF/LAN, Teste de Protocolo, Olho Mágico 296x240, Vision, Sentinela e Ronda.")
        lbl_sub.setProperty("role", "subtitle")
        lbl_sub.setWordWrap(True)
        tbox.addWidget(lbl_title)
        tbox.addWidget(lbl_sub)
        hdr.addLayout(tbox, stretch=1)

        self.btn_add_local = QPushButton("Adicionar Teste / Webcam")
        self.btn_add_local.clicked.connect(self._on_add_local_source)
        hdr.addWidget(self.btn_add_local)

        self.btn_scan = QPushButton("Escanear Rede (ONVIF/LAN)")
        self.btn_scan.setProperty("variant", "primary")
        self.btn_scan.clicked.connect(on_scan_network)
        hdr.addWidget(self.btn_scan)
        lay.addLayout(hdr)

        # Descoberta + Cadastro com DPAPI
        top_split = QHBoxLayout()
        top_split.setSpacing(10)

        # Lista esquerda
        left_box = QFrame()
        left_box.setProperty("surface", "elevated")
        ll = QVBoxLayout(left_box)
        ll.setContentsMargins(10, 10, 10, 10)
        ll.setSpacing(8)
        ll.addWidget(QLabel("Câmeras Cadastradas e Encontradas"))
        self.list_cams = QListWidget()
        self.list_cams.currentItemChanged.connect(self._on_select_list_item)
        ll.addWidget(self.list_cams, stretch=1)

        act_grid = QGridLayout()
        act_grid.setSpacing(6)
        btn_visor = QPushButton("Enviar ao Visor")
        btn_visor.setProperty("variant", "primary")
        btn_visor.clicked.connect(lambda: self._emit_with_selected(self._on_send_to_visor))
        btn_close_v = QPushButton("Fechar Visor")
        btn_close_v.clicked.connect(on_close_visor)
        btn_vision = QPushButton("Analisar IA")
        btn_vision.clicked.connect(lambda: self._emit_with_selected(self._on_analyze_vision))
        btn_del = QPushButton("Remover")
        btn_del.clicked.connect(lambda: self._emit_with_selected(self._on_remove_camera))
        act_grid.addWidget(btn_visor, 0, 0)
        act_grid.addWidget(btn_close_v, 0, 1)
        act_grid.addWidget(btn_vision, 1, 0)
        act_grid.addWidget(btn_del, 1, 1)
        ll.addLayout(act_grid)
        top_split.addWidget(left_box, stretch=5)

        # Formulario vertical limpo (1 campo largo por linha + previa 296:240)
        right_box = QFrame()
        right_box.setProperty("surface", "elevated")
        rl = QVBoxLayout(right_box)
        rl.setContentsMargins(12, 10, 12, 10)
        rl.setSpacing(8)

        form = QFormLayout()
        form.setLabelAlignment(Qt.AlignLeft | Qt.AlignVCenter)
        form.setFormAlignment(Qt.AlignTop)
        form.setHorizontalSpacing(10)
        form.setVerticalSpacing(6)
        form.setFieldGrowthPolicy(QFormLayout.ExpandingFieldsGrow)

        self.inp_name = QLineEdit()
        self.inp_name.setPlaceholderText("Ex: Portão Principal")
        form.addRow("Nome:", self.inp_name)

        self.inp_ip = QLineEdit()
        self.inp_ip.setPlaceholderText("192.168.1.50")
        form.addRow("IP:", self.inp_ip)

        self.inp_user = QLineEdit()
        self.inp_user.setPlaceholderText("admin")
        form.addRow("Usuário:", self.inp_user)

        self.inp_pass = QLineEdit()
        self.inp_pass.setEchoMode(QLineEdit.Password)
        self.inp_pass.setPlaceholderText("Protegida com DPAPI")
        form.addRow("Senha (DPAPI):", self.inp_pass)

        self.inp_custom_url = QLineEdit()
        self.inp_custom_url.setPlaceholderText("rtsp://... ou http://.../snapshot.jpg (opcional)")
        form.addRow("URL Custom:", self.inp_custom_url)

        rl.addLayout(form)

        self.chk_cam_sentinel = QCheckBox("Modo Sentinela (detectar movimento)")
        rl.addWidget(self.chk_cam_sentinel)

        btn_row = QHBoxLayout()
        btn_row.setSpacing(8)
        self.btn_probe = QPushButton("Testar Protocolo")
        self.btn_probe.clicked.connect(self._emit_probe)
        btn_save = QPushButton("Salvar Câmera")
        btn_save.setProperty("variant", "primary")
        btn_save.clicked.connect(self._emit_save)
        btn_row.addWidget(self.btn_probe)
        btn_row.addWidget(btn_save)
        rl.addLayout(btn_row)

        self.lbl_probe_status = QLabel("Preencha o IP ou selecione uma câmera da busca para testar.")
        self.lbl_probe_status.setProperty("role", "muted")
        self.lbl_probe_status.setWordWrap(True)
        rl.addWidget(self.lbl_probe_status)

        self.lbl_preview = QLabel("Prévia Snapshot (296:240)")
        self.lbl_preview.setAlignment(Qt.AlignCenter)
        self.lbl_preview.setFixedSize(198, 160)
        self.lbl_preview.setProperty("role", "badge")
        rl.addWidget(self.lbl_preview, alignment=Qt.AlignCenter)
        rl.addStretch(1)

        top_split.addWidget(right_box, stretch=6)
        lay.addLayout(top_split, stretch=1)

        # Barra Sentinela + Ronda Automatica + Historico (altura controlada)
        bot_box = QFrame()
        bot_box.setProperty("surface", "elevated")
        bot_box.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Maximum)
        bl = QVBoxLayout(bot_box)
        bl.setContentsMargins(10, 8, 10, 8)
        bl.setSpacing(6)

        mode_row = QHBoxLayout()
        self.chk_sentinel_global = QCheckBox("Ativar Modo Sentinela Global")
        self.chk_sentinel_global.toggled.connect(lambda checked: self._on_toggle_sentinel(checked))
        mode_row.addWidget(self.chk_sentinel_global)

        self.chk_patrol = QCheckBox("Ronda Automática")
        self.spn_patrol_s = QSpinBox()
        self.spn_patrol_s.setRange(5, 120)
        self.spn_patrol_s.setValue(10)
        self.spn_patrol_s.setSuffix(" s")
        self.chk_patrol.toggled.connect(lambda checked: self._on_toggle_patrol(checked, self.spn_patrol_s.value()))
        self.spn_patrol_s.valueChanged.connect(lambda val: self._on_toggle_patrol(self.chk_patrol.isChecked(), val))
        mode_row.addWidget(self.chk_patrol)
        mode_row.addWidget(self.spn_patrol_s)
        mode_row.addStretch(1)
        bl.addLayout(mode_row)

        self.list_events = QListWidget()
        self.list_events.setFixedHeight(86)
        bl.addWidget(self.list_events)

        lay.addWidget(bot_box)
        root.addWidget(card)

    def _emit_with_selected(self, fn):
        if self._selected_id:
            fn(self._selected_id)

    def _emit_probe(self):
        self._on_probe_protocol({
            "ip": self.inp_ip.text().strip(),
            "username": self.inp_user.text().strip(),
            "password": self.inp_pass.text(),
            "custom_url": self.inp_custom_url.text().strip(),
        })

    def _emit_save(self):
        self._on_save_camera({
            "id": self._selected_id,
            "name": self.inp_name.text().strip() or f"Cam {self.inp_ip.text().strip()}",
            "ip": self.inp_ip.text().strip(),
            "username": self.inp_user.text().strip(),
            "password": self.inp_pass.text(),
            "custom_url": self.inp_custom_url.text().strip(),
            "sentinel": self.chk_cam_sentinel.isChecked(),
            "mode": self._last_mode,
            "resolved_url": self._last_resolved_url,
        })

    def set_cameras(self, cameras: list[dict], discovered: list[dict] | None = None):
        if discovered is not None:
            self._discovered = list(discovered)
        self._cameras = list(cameras)
        self.list_cams.clear()

        known_ips = {c.get("ip") for c in self._cameras if c.get("ip")}
        for c in self._cameras:
            mode = c.get("mode", "")
            if c.get("sentinel"):
                tag = "SENTINELA"
            elif mode == "ESP32_DIRECT_JPEG":
                tag = "DIRETO"
            elif mode == "PC_BRIDGE_TEST":
                tag = "TESTE"
            elif mode == "PC_BRIDGE_WEBCAM":
                tag = "WEBCAM"
            else:
                tag = "BRIDGE"
            it = QListWidgetItem(f"[{tag}] {c.get('name')} ({c.get('ip') or 'Bridge local'})")
            it.setData(Qt.UserRole, ("saved", c))
            self.list_cams.addItem(it)

        for d in self._discovered:
            if d.get("ip") in known_ips:
                continue
            ports = ",".join(str(p) for p in d.get("ports", []))
            it = QListWidgetItem(f"[ENCONTRADA · {d.get('source', 'LAN')}] {d.get('name')} ({d.get('ip')}) portas:{ports}")
            it.setData(Qt.UserRole, ("discovered", d))
            self.list_cams.addItem(it)

    def select_camera_by_id(self, cam_id: str):
        for i in range(self.list_cams.count()):
            it = self.list_cams.item(i)
            meta = it.data(Qt.UserRole)
            if meta and meta[0] == "saved" and meta[1].get("id") == cam_id:
                self.list_cams.setCurrentItem(it)
                return

    def _on_select_list_item(self, current: QListWidgetItem | None, _prev=None):
        if not current:
            return
        meta = current.data(Qt.UserRole)
        if not meta:
            return
        kind, obj = meta
        if kind == "saved":
            self._selected_id = obj.get("id", "")
            self.inp_name.setText(obj.get("name", ""))
            self.inp_ip.setText(obj.get("ip", ""))
            self.inp_user.setText(obj.get("username", ""))
            self.inp_pass.setText("")
            self.inp_custom_url.setText(obj.get("custom_url", ""))
            self.chk_cam_sentinel.setChecked(bool(obj.get("sentinel", False)))
            self._last_mode = obj.get("mode", "ESP32_DIRECT_JPEG")
            self._last_resolved_url = ""
        else:
            self._selected_id = ""
            self.inp_name.setText(obj.get("name", ""))
            self.inp_ip.setText(obj.get("ip", ""))
            self.inp_custom_url.setText("")
            self.chk_cam_sentinel.setChecked(False)
            self._last_resolved_url = ""
            self.lbl_probe_status.setText("Câmera descoberta na rede. Clique em 'Testar Protocolo' para validar HTTP JPEG ou RTSP.")

    def set_probe_result(self, result: dict):
        ok = bool(result.get("ok"))
        self.lbl_probe_status.setText(str(result.get("summary", "")))
        if ok:
            self._last_mode = result.get("mode", "ESP32_DIRECT_JPEG")
            self._last_resolved_url = result.get("resolved_url", "")
            jpg = result.get("snapshot_bytes") or b""
            if jpg:
                self.set_preview_bytes(jpg)

    def set_preview_bytes(self, jpeg_bytes: bytes):
        img = QImage.fromData(jpeg_bytes)
        if img.isNull():
            return
        pm = QPixmap.fromImage(img).scaled(
            self.lbl_preview.size(),
            Qt.KeepAspectRatio,
            Qt.SmoothTransformation,
        )
        self.lbl_preview.setPixmap(pm)

    def add_event(self, ev: dict):
        txt = f"[{ev.get('ts', '--:--:--')}] {ev.get('kind', 'CAM')} · {ev.get('cam_name', '')}: {ev.get('summary', '')}"
        self.list_events.insertItem(0, txt)
        while self.list_events.count() > 30:
            self.list_events.takeItem(self.list_events.count() - 1)
