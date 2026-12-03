from __future__ import annotations

from PySide6.QtCore import QSettings

DARK_TOKENS = {
    "name": "dark",
    "bg_canvas": "#0b1118",
    "bg_surface": "#121a24",
    "bg_elevated": "#182330",
    "bg_subtle": "#0f1620",
    "border_hairline": "#233244",
    "border_strong": "#32465e",
    "ink_primary": "#edf4fb",
    "ink_secondary": "#98abc0",
    "ink_muted": "#6c8097",
    "accent_cyan": "#38bdf8",
    "accent_cyan_ink": "#04131c",
    "accent_cyan_soft": "rgba(56, 189, 248, 0.14)",
    "accent_green": "#34d399",
    "accent_amber": "#f59e0b",
    "accent_rose": "#fb7185",
    "bezel_outer": "#1b2636",
    "bezel_inner": "#070b11",
}

LIGHT_TOKENS = {
    "name": "light",
    "bg_canvas": "#eef3f7",
    "bg_surface": "#ffffff",
    "bg_elevated": "#f6f9fc",
    "bg_subtle": "#e7eef4",
    "border_hairline": "#d3dfe9",
    "border_strong": "#b6c8d8",
    "ink_primary": "#112130",
    "ink_secondary": "#496075",
    "ink_muted": "#687f95",
    "accent_cyan": "#007a94",
    "accent_cyan_ink": "#ffffff",
    "accent_cyan_soft": "rgba(0, 122, 148, 0.12)",
    "accent_green": "#15803d",
    "accent_amber": "#b45309",
    "accent_rose": "#be123c",
    "bezel_outer": "#cfdbe6",
    "bezel_inner": "#090e15",
}


def get_tokens(theme_name: str) -> dict[str, str]:
    return LIGHT_TOKENS if str(theme_name).lower() == "light" else DARK_TOKENS


def build_stylesheet(theme_name: str) -> str:
    t = get_tokens(theme_name)
    return f"""
        QMainWindow, QWidget {{
            background-color: {t['bg_canvas']};
            color: {t['ink_primary']};
            font-family: "Segoe UI", sans-serif;
            font-size: 13px;
        }}
        QFrame[surface="card"] {{
            background-color: {t['bg_surface']};
            border: 1px solid {t['border_hairline']};
            border-radius: 12px;
        }}
        QFrame[surface="elevated"] {{
            background-color: {t['bg_elevated']};
            border: 1px solid {t['border_hairline']};
            border-radius: 10px;
        }}
        QFrame[surface="subtle"] {{
            background-color: {t['bg_subtle']};
            border: 1px solid {t['border_hairline']};
            border-radius: 10px;
        }}
        QFrame[surface="topbar"] {{
            background-color: {t['bg_surface']};
            border-bottom: 1px solid {t['border_hairline']};
        }}
        QFrame[surface="rail"] {{
            background-color: {t['bg_subtle']};
            border-right: 1px solid {t['border_hairline']};
        }}
        QFrame[surface="bezel"] {{
            background-color: {t['bezel_outer']};
            border: 1px solid {t['border_strong']};
            border-radius: 16px;
        }}
        QLabel[role="title"] {{
            font-size: 15px;
            font-weight: 600;
            color: {t['ink_primary']};
            background: transparent;
        }}
        QLabel[role="subtitle"] {{
            font-size: 12px;
            color: {t['ink_secondary']};
            background: transparent;
        }}
        QLabel[role="muted"] {{
            font-size: 11px;
            color: {t['ink_muted']};
            background: transparent;
        }}
        QLabel[role="badge"] {{
            background-color: {t['bg_elevated']};
            border: 1px solid {t['border_hairline']};
            border-radius: 6px;
            padding: 3px 8px;
            font-size: 11px;
            color: {t['ink_secondary']};
        }}
        QLabel[role="status"] {{
            background-color: {t['bg_subtle']};
            border: none;
            border-radius: 7px;
            padding: 4px 10px;
            font-size: 12px;
            color: {t['ink_secondary']};
        }}
        QLabel {{
            background: transparent;
        }}
        QLineEdit, QTextEdit, QComboBox, QListWidget, QSpinBox, QTableWidget {{
            background-color: {t['bg_subtle']};
            border: 1px solid {t['border_strong']};
            border-radius: 8px;
            padding: 5px 9px;
            color: {t['ink_primary']};
            selection-background-color: {t['accent_cyan']};
            selection-color: {t['accent_cyan_ink']};
            min-height: 20px;
        }}
        QLineEdit:focus, QTextEdit:focus, QComboBox:focus, QSpinBox:focus, QListWidget:focus {{
            border-color: {t['accent_cyan']};
        }}
        QPushButton {{
            background-color: {t['bg_elevated']};
            border: 1px solid {t['border_strong']};
            border-radius: 8px;
            padding: 6px 12px;
            color: {t['ink_primary']};
            font-weight: 600;
            min-height: 20px;
        }}
        QPushButton:hover {{
            border-color: {t['accent_cyan']};
        }}
        QPushButton:disabled {{
            color: {t['ink_muted']};
            border-color: {t['border_hairline']};
        }}
        QPushButton[variant="primary"] {{
            background-color: {t['accent_cyan']};
            border-color: {t['accent_cyan']};
            color: {t['accent_cyan_ink']};
        }}
        QPushButton[variant="primary"]:hover {{
            opacity: 0.92;
        }}
        QPushButton[variant="danger"] {{
            background-color: {t['accent_rose']};
            border-color: {t['accent_rose']};
            color: #ffffff;
        }}
        QPushButton[variant="rail"] {{
            background-color: transparent;
            border: 1px solid transparent;
            border-radius: 10px;
            padding: 9px 12px;
            text-align: left;
            color: {t['ink_secondary']};
            font-weight: 500;
        }}
        QPushButton[variant="rail"]:hover {{
            background-color: {t['bg_elevated']};
            color: {t['ink_primary']};
        }}
        QPushButton[variant="rail"][active="true"] {{
            background-color: {t['accent_cyan_soft']};
            border-color: {t['accent_cyan']};
            color: {t['accent_cyan']};
            font-weight: 600;
        }}
        QTabWidget::pane {{
            border: 1px solid {t['border_hairline']};
            border-radius: 10px;
            background-color: {t['bg_surface']};
            padding: 6px;
        }}
        QTabBar::tab {{
            background-color: {t['bg_subtle']};
            color: {t['ink_secondary']};
            border: 1px solid {t['border_hairline']};
            padding: 6px 12px;
            border-top-left-radius: 8px;
            border-top-right-radius: 8px;
            margin-right: 4px;
            font-weight: 500;
        }}
        QTabBar::tab:selected {{
            background-color: {t['accent_cyan_soft']};
            color: {t['accent_cyan']};
            border-color: {t['accent_cyan']};
            font-weight: 600;
        }}
        QProgressBar {{
            background-color: {t['bg_subtle']};
            border: 1px solid {t['border_hairline']};
            border-radius: 6px;
            text-align: center;
            color: {t['ink_primary']};
            font-size: 11px;
            min-height: 18px;
        }}
        QProgressBar::chunk {{
            background-color: {t['accent_green']};
            border-radius: 5px;
        }}
        QSlider::groove:horizontal {{
            background: {t['bg_subtle']};
            height: 6px;
            border-radius: 3px;
        }}
        QSlider::handle:horizontal {{
            background: {t['accent_cyan']};
            width: 14px;
            height: 14px;
            margin: -4px 0;
            border-radius: 7px;
        }}
        QCheckBox {{
            spacing: 8px;
            background: transparent;
            color: {t['ink_primary']};
        }}
        QCheckBox::indicator {{
            width: 16px;
            height: 16px;
            border-radius: 4px;
            border: 1px solid {t['border_strong']};
            background-color: {t['bg_subtle']};
        }}
        QCheckBox::indicator:hover {{
            border-color: {t['accent_cyan']};
        }}
        QCheckBox::indicator:checked {{
            background-color: {t['accent_cyan']};
            border-color: {t['accent_cyan']};
        }}
        QScrollArea {{
            border: none;
            background: transparent;
        }}
        QScrollBar:vertical {{
            background: {t['bg_canvas']};
            width: 8px;
            border-radius: 4px;
        }}
        QScrollBar::handle:vertical {{
            background: {t['border_strong']};
            border-radius: 4px;
            min-height: 24px;
        }}
    """


class ThemeManager:
    """Gerencia tokens Dark/Light Theme e persistencia de preferencia da Bancada."""

    def __init__(self, initial: str | None = None):
        self.settings = QSettings("CafeSistemas", "CiborgueBancada")
        saved = self.settings.value("theme", "dark")
        self.current = str(initial or saved or "dark").lower()
        if self.current not in ("dark", "light"):
            self.current = "dark"

    def tokens(self) -> dict[str, str]:
        return get_tokens(self.current)

    def stylesheet(self) -> str:
        return build_stylesheet(self.current)

    def toggle(self) -> str:
        self.current = "light" if self.current == "dark" else "dark"
        self.settings.setValue("theme", self.current)
        return self.current

    def set_theme(self, mode: str) -> str:
        self.current = "light" if str(mode).lower() == "light" else "dark"
        self.settings.setValue("theme", self.current)
        return self.current
