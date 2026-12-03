from __future__ import annotations

from PySide6.QtCore import Qt, QTimer
from PySide6.QtWidgets import QDialog, QFrame, QHBoxLayout, QLabel, QPushButton, QVBoxLayout


class ToastBanner(QFrame):
    """Notificacao inline nao bloqueante alinhada aos tokens Light/Dark da Bancada."""

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setObjectName("ToastBanner")
        self.setProperty("surface", "elevated")
        self.setVisible(False)

        lay = QHBoxLayout(self)
        lay.setContentsMargins(12, 8, 10, 8)
        lay.setSpacing(10)

        self.lbl_tag = QLabel("INFO")
        self.lbl_tag.setStyleSheet("font-weight: 700; font-size: 11px;")
        lay.addWidget(self.lbl_tag)

        self.lbl_msg = QLabel("")
        self.lbl_msg.setWordWrap(True)
        lay.addWidget(self.lbl_msg, stretch=1)

        btn_close = QPushButton("Fechar")
        btn_close.clicked.connect(self.hide)
        lay.addWidget(btn_close)

        self._timer = QTimer(self)
        self._timer.setSingleShot(True)
        self._timer.timeout.connect(self.hide)

    def show_message(self, level: str, message: str, duration_ms: int = 5500):
        lvl = (level or "info").lower()
        palette = {
            "success": ("OK", "#34d399"),
            "warning": ("AVISO", "#f59e0b"),
            "error": ("ERRO", "#fb7185"),
            "info": ("INFO", "#38bdf8"),
        }
        tag, color = palette.get(lvl, palette["info"])
        self.lbl_tag.setText(tag)
        self.lbl_tag.setStyleSheet(f"color: {color}; font-weight: 700; font-size: 11px;")
        self.lbl_msg.setText(message)
        self.setStyleSheet(f"#ToastBanner {{ border: 1px solid {color}; border-radius: 10px; }}")
        self.setVisible(True)
        self._timer.start(max(1500, duration_ms))


class ConfirmDialog(QDialog):
    """Dialogo proprio de confirmacao (substitui QMessageBox/janelas nativas genericas)."""

    def __init__(
        self,
        title: str,
        message: str,
        confirm_text: str = "Confirmar",
        cancel_text: str = "Cancelar",
        danger: bool = False,
        parent=None,
    ):
        super().__init__(parent)
        self.setWindowTitle(title)
        self.setModal(True)
        self.setMinimumWidth(380)

        root = QVBoxLayout(self)
        root.setContentsMargins(16, 16, 16, 16)
        root.setSpacing(12)

        lbl_title = QLabel(title)
        lbl_title.setProperty("role", "title")
        root.addWidget(lbl_title)

        lbl_body = QLabel(message)
        lbl_body.setWordWrap(True)
        lbl_body.setProperty("role", "subtitle")
        root.addWidget(lbl_body)

        row = QHBoxLayout()
        row.addStretch(1)

        btn_cancel = QPushButton(cancel_text)
        btn_cancel.clicked.connect(self.reject)
        row.addWidget(btn_cancel)

        btn_ok = QPushButton(confirm_text)
        btn_ok.setProperty("variant", "danger" if danger else "primary")
        btn_ok.setDefault(True)
        btn_ok.clicked.connect(self.accept)
        row.addWidget(btn_ok)

        root.addLayout(row)
