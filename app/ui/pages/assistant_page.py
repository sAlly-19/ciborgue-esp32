from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtWidgets import (
    QComboBox,
    QFrame,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QListWidgetItem,
    QProgressBar,
    QPushButton,
    QSpinBox,
    QTabWidget,
    QVBoxLayout,
    QWidget,
)


class AssistantPage(QWidget):
    """Modulo Assistente NVS (Tarefas, Memorias, Pomodoro, Alarmes e Personalidade) sem emojis."""

    def __init__(self, send_serial_fn, trigger_widget_fn, parent=None):
        super().__init__(parent)
        self.send_serial = send_serial_fn
        self.trigger_widget = trigger_widget_fn
        self._last_pet = {
            "affection": 65,
            "energy": 85,
            "mood": 15,
            "label": "Animado",
            "pet_count": 0,
            "chat_count": 0,
        }
        self._desk_clock_on = False
        self._build_ui()

    def _build_ui(self):
        root = QVBoxLayout(self)
        root.setContentsMargins(0, 0, 0, 0)
        root.setSpacing(10)

        card = QFrame()
        card.setProperty("surface", "card")
        lay = QVBoxLayout(card)
        lay.setContentsMargins(14, 14, 14, 14)
        lay.setSpacing(10)

        lbl_title = QLabel("Assistente Pessoal sincronizado na Flash NVS")
        lbl_title.setProperty("role", "title")
        lbl_title.setWordWrap(True)
        lbl_sub = QLabel("Tarefas, memórias de longo prazo, Pomodoro, despertadores recorrentes e vínculo.")
        lbl_sub.setProperty("role", "subtitle")
        lbl_sub.setWordWrap(True)
        lay.addWidget(lbl_title)
        lay.addWidget(lbl_sub)

        self.tabs = QTabWidget()

        # Aba 1: Tarefas NVS
        tab_tasks = QWidget()
        t_lay = QVBoxLayout(tab_tasks)
        t_lay.setSpacing(8)
        self.list_tasks = QListWidget()
        t_lay.addWidget(self.list_tasks, stretch=1)

        row_t = QHBoxLayout()
        self.inp_task = QLineEdit()
        self.inp_task.setPlaceholderText("Nova tarefa para gravar na Flash NVS...")
        self.inp_task.returnPressed.connect(self._on_add_task)
        row_t.addWidget(self.inp_task, stretch=1)

        btn_add_t = QPushButton("Adicionar")
        btn_add_t.setProperty("variant", "primary")
        btn_add_t.clicked.connect(self._on_add_task)
        row_t.addWidget(btn_add_t)

        btn_done_t = QPushButton("Concluir Selecionada")
        btn_done_t.clicked.connect(self._on_done_task)
        row_t.addWidget(btn_done_t)

        btn_show_t = QPushButton("Ver Card no Visor")
        btn_show_t.clicked.connect(self._on_show_tasks_card)
        row_t.addWidget(btn_show_t)
        t_lay.addLayout(row_t)
        self.tabs.addTab(tab_tasks, "Tarefas NVS")

        # Aba 2: Memorias de Longo Prazo
        tab_mem = QWidget()
        m_lay = QVBoxLayout(tab_mem)
        m_lay.setSpacing(8)
        self.list_memories = QListWidget()
        m_lay.addWidget(self.list_memories, stretch=1)

        row_m = QHBoxLayout()
        self.inp_mem = QLineEdit()
        self.inp_mem.setPlaceholderText("Ex: Minha prova de Cálculo é dia 22 / Gosto de café sem açúcar...")
        self.inp_mem.returnPressed.connect(self._on_add_memory)
        row_m.addWidget(self.inp_mem, stretch=1)

        btn_add_m = QPushButton("Gravar Memória")
        btn_add_m.setProperty("variant", "primary")
        btn_add_m.clicked.connect(self._on_add_memory)
        row_m.addWidget(btn_add_m)

        btn_del_m = QPushButton("Remover")
        btn_del_m.clicked.connect(self._on_del_memory)
        row_m.addWidget(btn_del_m)
        m_lay.addLayout(row_m)
        self.tabs.addTab(tab_mem, "Memórias")

        # Aba 3: Pomodoro & Carinho
        tab_pomo = QWidget()
        p_lay = QVBoxLayout(tab_pomo)
        p_lay.setSpacing(10)

        row_p = QHBoxLayout()
        row_p.addWidget(QLabel("Meta:"))
        self.inp_pomo_goal = QLineEdit("Programar Projeto ESP32")
        row_p.addWidget(self.inp_pomo_goal, stretch=1)
        row_p.addWidget(QLabel("Foco (min):"))
        self.spn_focus = QSpinBox()
        self.spn_focus.setRange(1, 120)
        self.spn_focus.setValue(25)
        row_p.addWidget(self.spn_focus)
        row_p.addWidget(QLabel("Pausa (min):"))
        self.spn_break = QSpinBox()
        self.spn_break.setRange(1, 60)
        self.spn_break.setValue(5)
        row_p.addWidget(self.spn_break)
        p_lay.addLayout(row_p)

        row_p_btns = QHBoxLayout()
        btn_start_p = QPushButton("Iniciar Pomodoro no ESP32")
        btn_start_p.setProperty("variant", "primary")
        btn_start_p.clicked.connect(self._on_start_pomodoro)
        row_p_btns.addWidget(btn_start_p)

        btn_stop_p = QPushButton("Parar Pomodoro")
        btn_stop_p.clicked.connect(lambda: self.send_serial("CMD:POMO_STOP"))
        row_p_btns.addWidget(btn_stop_p)

        btn_pet = QPushButton("Fazer Carinho (GPIO 1)")
        btn_pet.setProperty("variant", "danger")
        btn_pet.clicked.connect(lambda: self.send_serial("CMD:PET"))
        row_p_btns.addWidget(btn_pet)
        p_lay.addLayout(row_p_btns)

        self.lbl_pomo_status = QLabel("Pronto para iniciar sessão de estudo focada.")
        self.lbl_pomo_status.setProperty("role", "subtitle")
        self.lbl_pomo_status.setWordWrap(True)
        p_lay.addWidget(self.lbl_pomo_status)
        p_lay.addStretch(1)
        self.tabs.addTab(tab_pomo, "Pomodoro e Vínculo")

        # Aba 4: Alarmes & Humor
        tab_alm = QWidget()
        a_lay = QVBoxLayout(tab_alm)
        a_lay.setSpacing(8)

        row_add_a = QHBoxLayout()
        self.spn_alm_hour = QSpinBox()
        self.spn_alm_hour.setRange(0, 23)
        self.spn_alm_hour.setValue(7)
        self.spn_alm_hour.setPrefix("H:")
        self.spn_alm_min = QSpinBox()
        self.spn_alm_min.setRange(0, 59)
        self.spn_alm_min.setValue(0)
        self.spn_alm_min.setPrefix("M:")

        self.cmb_alm_mask = QComboBox()
        self.cmb_alm_mask.addItem("Todos os dias", 0x7F)
        self.cmb_alm_mask.addItem("Seg a Sex", 0x3E)
        self.cmb_alm_mask.addItem("Fim de semana", 0x41)
        self.cmb_alm_mask.addItem("Único", 0)

        self.inp_alm_label = QLineEdit()
        self.inp_alm_label.setPlaceholderText("Rótulo (ex: Acordar)")

        btn_alm_add = QPushButton("Adicionar Alarme")
        btn_alm_add.setProperty("variant", "primary")
        btn_alm_add.clicked.connect(self._on_add_alarm)

        row_add_a.addWidget(self.spn_alm_hour)
        row_add_a.addWidget(self.spn_alm_min)
        row_add_a.addWidget(self.cmb_alm_mask)
        row_add_a.addWidget(self.inp_alm_label, stretch=1)
        row_add_a.addWidget(btn_alm_add)
        a_lay.addLayout(row_add_a)

        self.list_alarms = QListWidget()
        a_lay.addWidget(self.list_alarms, stretch=1)

        row_alm_btns = QHBoxLayout()
        btn_alm_del = QPushButton("Remover")
        btn_alm_del.clicked.connect(self._on_del_alarm)
        btn_alm_stop = QPushButton("Silenciar Alarme")
        btn_alm_stop.setProperty("variant", "danger")
        btn_alm_stop.clicked.connect(lambda: self.send_serial("CMD:ALARM_STOP"))
        btn_mood_card = QPushButton("Ver Card Humor")
        btn_mood_card.clicked.connect(self._on_show_mood_card)
        self.btn_tab_desk_clock = QPushButton("Relógio de Mesa")
        self.btn_tab_desk_clock.clicked.connect(self._on_toggle_desk_clock)
        row_alm_btns.addWidget(btn_alm_del)
        row_alm_btns.addWidget(btn_alm_stop)
        row_alm_btns.addWidget(btn_mood_card)
        row_alm_btns.addWidget(self.btn_tab_desk_clock)
        a_lay.addLayout(row_alm_btns)

        row_mood = QHBoxLayout()
        self.bar_affection = QProgressBar()
        self.bar_affection.setRange(0, 100)
        self.bar_affection.setValue(65)
        self.bar_affection.setFormat("Afeto: %p%")
        self.bar_energy = QProgressBar()
        self.bar_energy.setRange(0, 100)
        self.bar_energy.setValue(85)
        self.bar_energy.setFormat("Energia: %p%")
        self.lbl_mood_state = QLabel("Humor: Animado (+15)")
        self.lbl_mood_state.setProperty("role", "badge")
        row_mood.addWidget(self.bar_affection)
        row_mood.addWidget(self.bar_energy)
        row_mood.addWidget(self.lbl_mood_state)
        a_lay.addLayout(row_mood)

        self.tabs.addTab(tab_alm, "Alarmes e Humor")

        lay.addWidget(self.tabs, stretch=1)
        root.addWidget(card)

    def _on_add_task(self):
        txt = self.inp_task.text().strip()
        if txt:
            self.inp_task.clear()
            self.send_serial(f"CMD:TASK_ADD={txt}")

    def _on_show_tasks_card(self):
        self.send_serial("CMD:TASKS_CARD")
        self.trigger_widget({"type": "TASKS"})

    def _on_done_task(self):
        item = self.list_tasks.currentItem()
        if item:
            tid = item.data(Qt.UserRole)
            if tid is not None:
                self.send_serial(f"CMD:TASK_DONE={tid}")

    def _on_add_memory(self):
        txt = self.inp_mem.text().strip()
        if txt:
            self.inp_mem.clear()
            self.send_serial(f"CMD:MEM_ADD={txt}")

    def _on_del_memory(self):
        row = self.list_memories.currentRow()
        if row >= 0:
            self.send_serial(f"CMD:MEM_DEL={row + 1}")

    def _on_start_pomodoro(self):
        f_min = self.spn_focus.value()
        b_min = self.spn_break.value()
        goal = self.inp_pomo_goal.text().strip() or "Foco Total"
        self.send_serial(f"CMD:POMO_START={f_min}|{b_min}|{goal}")
        self.trigger_widget({"type": "POMODORO"})

    def update_tasks_list(self, tasks: list):
        self.list_tasks.clear()
        for t in tasks or []:
            tid = t.get("id", 1)
            title = t.get("title", "")
            done = t.get("done", False)
            prefix = "[OK]" if done else "[  ]"
            it = QListWidgetItem(f"{prefix} #{tid} · {title}")
            it.setData(Qt.UserRole, tid)
            self.list_tasks.addItem(it)

    def update_memories_list(self, memories: list):
        self.list_memories.clear()
        for idx, m in enumerate(memories or [], start=1):
            self.list_memories.addItem(f"[{idx}] {m}")

    def update_pomodoro_status(self, pomo: dict):
        if pomo.get("active", False):
            rem = int(pomo.get("rem_s", 0))
            phase = "FOCO" if pomo.get("phase") == "FOCUS" else "PAUSA"
            goal = pomo.get("goal", "")
            self.lbl_pomo_status.setText(f"Pomodoro Ativo ({phase}): {rem // 60:02d}:{rem % 60:02d} restantes — Meta: {goal}")
        else:
            self.lbl_pomo_status.setText("Pronto para iniciar sessão de estudo focada.")

    def _on_add_alarm(self):
        hh = self.spn_alm_hour.value()
        mm = self.spn_alm_min.value()
        mask = self.cmb_alm_mask.currentData()
        lbl = self.inp_alm_label.text().strip() or "Despertador"
        self.inp_alm_label.clear()
        self.send_serial(f"CMD:ALARM_ADD={hh}|{mm}|{mask}|{lbl}")

    def _on_del_alarm(self):
        item = self.list_alarms.currentItem()
        if item:
            aid = item.data(Qt.UserRole)
            if aid is not None:
                self.send_serial(f"CMD:ALARM_DEL={aid}")

    def _on_show_mood_card(self):
        self.send_serial("CMD:MOOD_CARD")
        self.trigger_widget({"type": "MOOD", **self._last_pet})

    def _on_toggle_desk_clock(self):
        nxt = not self._desk_clock_on
        self.set_desk_clock_ui(nxt)
        self.send_serial(f"CMD:DESK_CLOCK={'1' if nxt else '0'}")
        self.trigger_widget({"type": "DESK_CLOCK" if nxt else "NONE"})

    def set_desk_clock_ui(self, active: bool):
        self._desk_clock_on = bool(active)
        self.btn_tab_desk_clock.setText("Sair do Relógio" if self._desk_clock_on else "Relógio de Mesa")

    def update_alarms_list(self, alarms: list):
        self.list_alarms.clear()
        mask_map = {
            0x7F: "Todos os dias",
            0x3E: "Seg a Sex",
            0x41: "Fim de semana",
            0: "Único",
        }
        for a in alarms or []:
            aid = a.get("id", 1)
            hhmm = a.get("time") or f"{int(a.get('hour', 7)):02d}:{int(a.get('minute', 0)):02d}"
            mask = int(a.get("daysMask", 0x7F))
            en = bool(a.get("enabled", True))
            lbl = a.get("label", "Alarme")
            prefix = "ATIVO" if en else "PAUSADO"
            m_txt = mask_map.get(mask, "Recorrente")
            it = QListWidgetItem(f"[{prefix}] #{aid} · {hhmm} · {lbl} ({m_txt})")
            it.setData(Qt.UserRole, aid)
            self.list_alarms.addItem(it)

    def update_personality_status(self, pet: dict):
        if not isinstance(pet, dict):
            return
        self._last_pet.update(pet)
        aff = max(0, min(100, int(self._last_pet.get("affection", 65))))
        eng = max(0, min(100, int(self._last_pet.get("energy", 85))))
        mood = int(self._last_pet.get("mood", 15))
        lbl = str(self._last_pet.get("label", "Animado"))
        self.bar_affection.setValue(aff)
        self.bar_energy.setValue(eng)
        self.lbl_mood_state.setText(f"Humor: {lbl} ({mood:+d})")
