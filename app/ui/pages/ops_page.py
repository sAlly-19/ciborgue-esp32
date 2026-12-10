from __future__ import annotations

import html
import re
import time
from PySide6.QtCore import Qt
from PySide6.QtWidgets import (
    QComboBox,
    QFrame,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QPushButton,
    QTextEdit,
    QVBoxLayout,
    QWidget,
)


_TAG_RE = re.compile(r"<[^>]+>")


class OpsPage(QWidget):
    """Modulo Operacao & Chat Gemini com filtro de logs e historico estruturado na UI."""

    def __init__(self, on_send_chat, on_clear_history, parent=None):
        super().__init__(parent)
        self._on_send_chat = on_send_chat
        self._entries: list[tuple[str, str]] = []  # (category, html_line)

        root = QVBoxLayout(self)
        root.setContentsMargins(0, 0, 0, 0)
        root.setSpacing(10)

        card = QFrame()
        card.setProperty("surface", "card")
        lay = QVBoxLayout(card)
        lay.setContentsMargins(14, 14, 14, 14)
        lay.setSpacing(10)

        hdr = QHBoxLayout()
        title_box = QVBoxLayout()
        title_box.setSpacing(2)
        lbl_title = QLabel("Conversa com o Cérebro Gemini e Fluxo de Eventos")
        lbl_title.setProperty("role", "title")
        lbl_title.setWordWrap(True)
        lbl_sub = QLabel("Respostas em voz alta, comandos locais, rede Multi-Ciborgue e alertas das câmeras.")
        lbl_sub.setProperty("role", "subtitle")
        lbl_sub.setWordWrap(True)
        title_box.addWidget(lbl_title)
        title_box.addWidget(lbl_sub)
        hdr.addLayout(title_box, stretch=1)

        self.cmb_filter = QComboBox()
        for cat in ("Todos", "Conversa", "Rede", "Câmeras", "Sistema"):
            self.cmb_filter.addItem(cat)
        self.cmb_filter.currentIndexChanged.connect(self._render_logs)
        hdr.addWidget(self.cmb_filter)

        btn_clear = QPushButton("Limpar Histórico")
        btn_clear.clicked.connect(on_clear_history)
        hdr.addWidget(btn_clear)
        lay.addLayout(hdr)

        self.txt_log = QTextEdit()
        self.txt_log.setReadOnly(True)
        lay.addWidget(self.txt_log, stretch=1)

        inp_row = QHBoxLayout()
        inp_row.setSpacing(8)
        self.inp_chat = QLineEdit()
        self.inp_chat.setPlaceholderText("Ex: 'Anote tarefa revisar C++', 'Mostre a câmera do portão', 'Mande recado para a sala'...")
        self.inp_chat.returnPressed.connect(self._emit_send)
        inp_row.addWidget(self.inp_chat, stretch=1)

        btn_send = QPushButton("Enviar ao Ciborgue")
        btn_send.setProperty("variant", "primary")
        btn_send.clicked.connect(self._emit_send)
        inp_row.addWidget(btn_send)
        lay.addLayout(inp_row)

        root.addWidget(card)

    def _emit_send(self):
        text = self.inp_chat.text().strip()
        if not text:
            return
        self.inp_chat.clear()
        self._on_send_chat(text)

    @staticmethod
    def _infer_category(raw: str) -> str:
        plain = _TAG_RE.sub("", raw).lower()
        if "ciborgue" in plain or "voce:" in plain or "convers" in plain or "voz" in plain or "push-to-talk" in plain:
            return "Conversa"
        if "mesh" in plain or "virtual" in plain or "recado" in plain or "squad" in plain or "lan" in plain:
            return "Rede"
        if "camera" in plain or "câmera" in plain or "sentinela" in plain or "ronda" in plain or "vision" in plain:
            return "Câmeras"
        return "Sistema"

    def append_log(self, msg_html: str, category: str | None = None):
        ts = time.strftime("%H:%M:%S")
        cat = category or self._infer_category(msg_html)
        line = f"<span style='color:#6c8097'>[{ts}]</span> {msg_html}"
        self._entries.append((cat, line))
        if len(self._entries) > 400:
            self._entries = self._entries[-400:]
        selected = self.cmb_filter.currentText()
        if selected in ("Todos", cat):
            self.txt_log.append(line)

    def _render_logs(self):
        selected = self.cmb_filter.currentText()
        self.txt_log.clear()
        for cat, line in self._entries:
            if selected in ("Todos", cat):
                self.txt_log.append(line)

    def clear_logs(self):
        self._entries.clear()
        self.txt_log.clear()

    def append_plain_note(self, prefix: str, message: str, category: str = "Sistema"):
        safe_p = html.escape(prefix)
        safe_m = html.escape(message)
        self.append_log(f"<b>[{safe_p}]</b> {safe_m}", category=category)
