from __future__ import annotations

from PySide6.QtCore import QSize, Qt
from PySide6.QtWidgets import (
    QComboBox,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QProgressBar,
    QPushButton,
    QSizePolicy,
    QSlider,
    QVBoxLayout,
)

from app.config import GEMINI_VOICES
from app.extra_faces import EXTRA_FACES
from app.ui.icons import make_color_dot_icon


BASE_EMOTIONS = [
    ("Feliz", "HAPPY"),
    ("Neutro", "NEUTRAL"),
    ("Surpreso", "SURPRISED"),
    ("Piscadinha", "WINK"),
    ("Apaixonado", "LOVE"),
    ("Triste", "SAD"),
    ("Bravo", "ANGRY"),
    ("Sonolento", "SLEEPY"),
    ("Medo", "FEAR"),
    ("Nojo", "DISGUST"),
    ("Desprezo", "CONTEMPT"),
    ("Vergonha", "SHAME"),
    ("Desespero", "DESPAIR"),
    ("Malícia", "MALICE"),
    ("Curioso", "CURIOUS"),
    ("Tédio", "BORED"),
    ("Silêncio", "SILENT"),
    ("Anjinho", "ANGEL"),
    ("Chavoso", "COOL"),
    ("Louco", "CRAZY"),
    ("Mentiroso", "LIAR"),
]

LED_PRESETS = [
    ("Vermelho", "vermelho,solido", "#ef4444"),
    ("Verde", "verde,solido", "#22c55e"),
    ("Azul", "azul,pulsar", "#38bdf8"),
    ("Roxo", "roxo,pulsar", "#a855f7"),
    ("Arco-Íris", "ciano,arco_iris", "#2dd4bf"),
    ("Alerta", "laranja,alerta", "#f59e0b"),
    ("Branco", "branco,solido", "#e2e8f0"),
    ("Apagar", "desligar,solido", "#475569"),
]


class StagePanel(QFrame):
    """Palco central-esquerdo fixo da Proposta A com visor 296x240 e controles imediatos."""

    def __init__(
        self,
        face_canvas,
        mic_list: list[tuple[int, str]],
        on_emotion_selected,
        on_led_selected,
        on_toggle_desk_clock,
        on_show_tasks,
        on_show_mood,
        on_pet,
        on_brightness_apply,
        on_voice_changed,
        on_mic_changed,
        on_test_voice,
        on_listen_now=None,
        on_wake_thresh_apply=None,
        parent=None,
    ):
        super().__init__(parent)
        self.face_canvas = face_canvas
        self._on_listen_now = on_listen_now
        self._on_wake_thresh_apply = on_wake_thresh_apply
        self.setProperty("surface", "card")
        self._last_device_brightness: int | None = None
        self._last_device_wake_thresh: int | None = None

        root = QVBoxLayout(self)
        root.setContentsMargins(10, 10, 10, 10)
        root.setSpacing(6)

        # Cabecalho discreto do visor
        hdr = QHBoxLayout()
        lbl_title = QLabel("Visor Estardyn 2.01\"")
        lbl_title.setProperty("role", "title")
        hdr.addWidget(lbl_title)
        hdr.addStretch(1)
        lbl_res = QLabel("296x240 · 50 FPS")
        lbl_res.setProperty("role", "badge")
        hdr.addWidget(lbl_res)
        root.addLayout(hdr)

        # Moldura do simulador fisico travada para nunca cortar o visor
        bezel = QFrame()
        bezel.setProperty("surface", "bezel")
        bezel.setFixedSize(self.face_canvas.width() + 14, self.face_canvas.height() + 14)
        bezel_lay = QVBoxLayout(bezel)
        bezel_lay.setContentsMargins(7, 7, 7, 7)
        bezel_lay.addWidget(self.face_canvas, alignment=Qt.AlignCenter)
        root.addWidget(bezel, alignment=Qt.AlignHCenter)

        lbl_hint = QLabel("Clique no topo do visor para fazer carinho ou toque para fechar um card.")
        lbl_hint.setProperty("role", "muted")
        lbl_hint.setWordWrap(True)
        lbl_hint.setAlignment(Qt.AlignCenter)
        root.addWidget(lbl_hint)

        # Expressao + Brilho TFT
        row_ctrl = QHBoxLayout()
        row_ctrl.setSpacing(6)

        card_emo = QFrame()
        card_emo.setProperty("surface", "elevated")
        emo_lay = QVBoxLayout(card_emo)
        emo_lay.setContentsMargins(8, 6, 8, 6)
        emo_lay.setSpacing(3)
        lbl_emo = QLabel("Expressão (50 faces)")
        lbl_emo.setProperty("role", "muted")
        emo_lay.addWidget(lbl_emo)

        self.cmb_emotion = QComboBox()
        self.cmb_emotion.setAccessibleName("Expressão do Ciborgue")
        self.cmb_emotion.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
        self.cmb_emotion.setMinimumContentsLength(10)
        self.cmb_emotion.setMaxVisibleItems(14)
        emotions = list(BASE_EMOTIONS)
        emotions.extend((face[0], code) for code, face in EXTRA_FACES.items())
        for label, code in emotions:
            self.cmb_emotion.addItem(label, code)
        self.cmb_emotion.setCurrentIndex(self.cmb_emotion.findData("NEUTRAL"))
        self.cmb_emotion.activated.connect(on_emotion_selected)
        emo_lay.addWidget(self.cmb_emotion)
        row_ctrl.addWidget(card_emo, stretch=1)

        card_bri = QFrame()
        card_bri.setProperty("surface", "elevated")
        bri_lay = QVBoxLayout(card_bri)
        bri_lay.setContentsMargins(8, 6, 8, 6)
        bri_lay.setSpacing(3)

        bri_top = QHBoxLayout()
        lbl_bri = QLabel("Brilho TFT")
        lbl_bri.setProperty("role", "muted")
        self.lbl_bri_val = QLabel("--")
        self.lbl_bri_val.setProperty("role", "muted")
        bri_top.addWidget(lbl_bri)
        bri_top.addStretch(1)
        bri_top.addWidget(self.lbl_bri_val)
        bri_lay.addLayout(bri_top)

        bri_row = QHBoxLayout()
        self.slider_brightness = QSlider(Qt.Horizontal)
        self.slider_brightness.setRange(10, 255)
        self.slider_brightness.setValue(220)
        self.slider_brightness.setEnabled(False)
        self.slider_brightness.valueChanged.connect(self._on_slider_changed)
        bri_row.addWidget(self.slider_brightness, stretch=1)

        self.btn_apply_brightness = QPushButton("Aplicar")
        self.btn_apply_brightness.setEnabled(False)
        self.btn_apply_brightness.clicked.connect(lambda: on_brightness_apply(self.slider_brightness.value()))
        bri_row.addWidget(self.btn_apply_brightness)
        bri_lay.addLayout(bri_row)
        row_ctrl.addWidget(card_bri, stretch=1)

        root.addLayout(row_ctrl)

        # LED RGB WS2812 + Acoes rapidas
        card_led = QFrame()
        card_led.setProperty("surface", "elevated")
        led_lay = QVBoxLayout(card_led)
        led_lay.setContentsMargins(8, 6, 8, 6)
        led_lay.setSpacing(4)

        lbl_led = QLabel("LED RGB WS2812 e Ações do Visor")
        lbl_led.setProperty("role", "muted")
        led_lay.addWidget(lbl_led)

        led_grid = QGridLayout()
        led_grid.setSpacing(5)
        for idx, (label, cmd_val, hex_col) in enumerate(LED_PRESETS):
            btn = QPushButton(label)
            btn.setToolTip(f"Aplicar LED: {label}")
            btn.setIcon(make_color_dot_icon(hex_col, 10))
            btn.setIconSize(QSize(10, 10))
            btn.setStyleSheet("padding: 5px 6px;")
            btn.clicked.connect(lambda _, v=cmd_val: on_led_selected(v))
            led_grid.addWidget(btn, idx // 4, idx % 4)
        led_lay.addLayout(led_grid)

        quick_row = QHBoxLayout()
        quick_row.setSpacing(6)
        self.btn_desk_clock = QPushButton("Relógio")
        self.btn_desk_clock.clicked.connect(on_toggle_desk_clock)
        quick_row.addWidget(self.btn_desk_clock)

        btn_tasks = QPushButton("Tarefas")
        btn_tasks.clicked.connect(on_show_tasks)
        quick_row.addWidget(btn_tasks)

        btn_mood = QPushButton("Humor")
        btn_mood.clicked.connect(on_show_mood)
        quick_row.addWidget(btn_mood)

        btn_pet = QPushButton("Carinho")
        btn_pet.setProperty("variant", "danger")
        btn_pet.clicked.connect(on_pet)
        quick_row.addWidget(btn_pet)

        led_lay.addLayout(quick_row)
        root.addWidget(card_led)

        # Voz e Microfone compactos (sem duplicar Ouvir Agora da barra superior)
        card_voice = QFrame()
        card_voice.setProperty("surface", "elevated")
        v_lay = QGridLayout(card_voice)
        v_lay.setContentsMargins(8, 6, 8, 6)
        v_lay.setSpacing(5)
        v_lay.setColumnStretch(1, 1)

        v_lay.addWidget(QLabel("Voz:"), 0, 0)
        self.cmb_voice = QComboBox()
        self.cmb_voice.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
        self.cmb_voice.setMinimumContentsLength(12)
        for code, label in GEMINI_VOICES:
            self.cmb_voice.addItem(label, userData=code)
        self.cmb_voice.currentIndexChanged.connect(on_voice_changed)
        v_lay.addWidget(self.cmb_voice, 0, 1)

        btn_test_voice = QPushButton("Testar Voz")
        btn_test_voice.clicked.connect(on_test_voice)
        v_lay.addWidget(btn_test_voice, 0, 2)

        v_lay.addWidget(QLabel("Microfone:"), 1, 0)
        self.cmb_mic = QComboBox()
        self.cmb_mic.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon)
        self.cmb_mic.setMinimumContentsLength(12)
        for dev_id, dev_name in mic_list:
            self.cmb_mic.addItem(dev_name, userData=dev_id)
        self.cmb_mic.currentIndexChanged.connect(on_mic_changed)
        v_lay.addWidget(self.cmb_mic, 1, 1, 1, 2)

        self.bar_mic = QProgressBar()
        self.bar_mic.setRange(0, 100)
        self.bar_mic.setValue(0)
        self.bar_mic.setFormat("Nível do microfone: %p%")
        v_lay.addWidget(self.bar_mic, 2, 0, 1, 3)

        self.lbl_wake_val = QLabel("Wake: 75%")
        self.lbl_wake_val.setProperty("role", "muted")
        v_lay.addWidget(self.lbl_wake_val, 3, 0)

        self.slider_wake_thresh = QSlider(Qt.Horizontal)
        self.slider_wake_thresh.setRange(50, 95)
        self.slider_wake_thresh.setValue(75)
        self.slider_wake_thresh.valueChanged.connect(self._on_wake_slider_changed)
        v_lay.addWidget(self.slider_wake_thresh, 3, 1)

        self.btn_apply_wake = QPushButton("Aplicar")
        self.btn_apply_wake.clicked.connect(
            lambda: self._on_wake_thresh_apply(self.slider_wake_thresh.value())
            if self._on_wake_thresh_apply else None
        )
        v_lay.addWidget(self.btn_apply_wake, 3, 2)

        root.addWidget(card_voice)
        root.addStretch(1)

    def _on_slider_changed(self, value: int):
        self.lbl_bri_val.setText(str(value))
        self.btn_apply_brightness.setEnabled(
            self._last_device_brightness is not None and value != self._last_device_brightness
        )

    def sync_brightness_from_device(self, value: int):
        if not (0 <= value <= 255):
            return
        old = self._last_device_brightness
        self._last_device_brightness = value
        if not self.slider_brightness.isEnabled() or self.slider_brightness.value() == old:
            self.slider_brightness.setValue(value)
        self.slider_brightness.setEnabled(True)
        self.lbl_bri_val.setText(str(self.slider_brightness.value()))
        self.btn_apply_brightness.setEnabled(self.slider_brightness.value() != value)

    def _on_wake_slider_changed(self, value: int):
        self.lbl_wake_val.setText(f"Wake: {value}%")

    def sync_wake_thresh_from_device(self, value: int):
        if not (50 <= value <= 95):
            return
        old = self._last_device_wake_thresh
        self._last_device_wake_thresh = value
        if old is None or self.slider_wake_thresh.value() == old:
            self.slider_wake_thresh.setValue(value)
        self.lbl_wake_val.setText(f"Wake: {self.slider_wake_thresh.value()}%")

    def set_desk_clock_ui(self, active: bool):
        if active:
            self.btn_desk_clock.setProperty("variant", "primary")
            self.btn_desk_clock.setText("Sair Relógio")
        else:
            self.btn_desk_clock.setProperty("variant", "")
            self.btn_desk_clock.setText("Relógio")
        self.btn_desk_clock.style().unpolish(self.btn_desk_clock)
        self.btn_desk_clock.style().polish(self.btn_desk_clock)

    def set_emotion_code(self, code: str):
        idx = self.cmb_emotion.findData(code)
        if idx >= 0:
            self.cmb_emotion.setCurrentIndex(idx)
