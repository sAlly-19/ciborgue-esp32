from __future__ import annotations

from PySide6.QtCore import Qt, QRectF, QPointF
from PySide6.QtGui import QColor, QIcon, QPainter, QPainterPath, QPen, QPixmap


def make_icon(name: str, color: str = "#98abc0", size: int = 18) -> QIcon:
    """Desenha icone vetorial limpo via QPainter (zero emojis em toda a UI)."""
    pm = QPixmap(size, size)
    pm.fill(Qt.transparent)
    p = QPainter(pm)
    p.setRenderHint(QPainter.Antialiasing, True)
    pen = QPen(QColor(color), max(1.4, size * 0.095), Qt.SolidLine, Qt.RoundCap, Qt.RoundJoin)
    p.setPen(pen)
    p.setBrush(Qt.NoBrush)

    s = float(size)
    u = s / 24.0

    def pt(x: float, y: float) -> QPointF:
        return QPointF(x * u, y * u)

    def rect(x: float, y: float, w: float, h: float) -> QRectF:
        return QRectF(x * u, y * u, w * u, h * u)

    if name == "ops":
        p.drawRoundedRect(rect(3, 3, 7, 7), 1.5, 1.5)
        p.drawRoundedRect(rect(14, 3, 7, 7), 1.5, 1.5)
        p.drawRoundedRect(rect(3, 14, 7, 7), 1.5, 1.5)
        p.drawRoundedRect(rect(14, 14, 7, 7), 1.5, 1.5)
    elif name == "assistant":
        p.drawRoundedRect(rect(4, 3, 16, 18), 2.0, 2.0)
        p.drawLine(pt(8, 9), pt(16, 9))
        p.drawLine(pt(8, 13), pt(16, 13))
        p.drawLine(pt(8, 17), pt(13, 17))
    elif name == "mesh":
        p.drawEllipse(pt(6, 12), 2.8 * u, 2.8 * u)
        p.drawEllipse(pt(18, 6), 2.8 * u, 2.8 * u)
        p.drawEllipse(pt(18, 18), 2.8 * u, 2.8 * u)
        p.drawLine(pt(8.5, 10.7), pt(15.3, 7.3))
        p.drawLine(pt(8.5, 13.3), pt(15.3, 16.7))
    elif name == "camera":
        p.drawRoundedRect(rect(3, 7, 18, 13), 2.5, 2.5)
        p.drawLine(pt(8, 7), pt(10, 4))
        p.drawLine(pt(10, 4), pt(14, 4))
        p.drawLine(pt(14, 4), pt(16, 7))
        p.drawEllipse(pt(12, 13.5), 3.2 * u, 3.2 * u)
    elif name == "system":
        p.drawEllipse(pt(12, 12), 3.2 * u, 3.2 * u)
        p.drawEllipse(pt(12, 12), 7.4 * u, 7.4 * u)
    elif name == "mic":
        p.drawRoundedRect(rect(9, 3, 6, 10), 3.0, 3.0)
        p.drawArc(rect(6, 7, 12, 10), 180 * 16, 180 * 16)
        p.drawLine(pt(12, 17), pt(12, 21))
        p.drawLine(pt(9, 21), pt(15, 21))
    elif name == "sun":
        p.drawEllipse(pt(12, 12), 4.2 * u, 4.2 * u)
        for dx, dy in ((0, -8), (0, 8), (-8, 0), (8, 0), (-5.5, -5.5), (5.5, 5.5), (-5.5, 5.5), (5.5, -5.5)):
            p.drawLine(pt(12 + dx * 0.72, 12 + dy * 0.72), pt(12 + dx, 12 + dy))
    elif name == "moon":
        path = QPainterPath()
        path.moveTo(pt(16, 15.5))
        path.arcTo(rect(5, 4, 14, 15), 25, 250)
        p.drawPath(path)
    elif name == "heart":
        path = QPainterPath()
        path.moveTo(pt(12, 20))
        path.cubicTo(pt(4, 14), pt(4, 6.5), pt(8.5, 6.5))
        path.cubicTo(pt(10.5, 6.5), pt(12, 8.5), pt(12, 8.5))
        path.cubicTo(pt(12, 8.5), pt(13.5, 6.5), pt(15.5, 6.5))
        path.cubicTo(pt(20, 6.5), pt(20, 14), pt(12, 20))
        p.drawPath(path)
    elif name == "clock":
        p.drawEllipse(pt(12, 12), 8.2 * u, 8.2 * u)
        p.drawLine(pt(12, 12), pt(12, 7.5))
        p.drawLine(pt(12, 12), pt(16, 14))
    elif name == "send":
        p.drawLine(pt(4, 12), pt(20, 5))
        p.drawLine(pt(20, 5), pt(13, 20))
        p.drawLine(pt(13, 20), pt(10, 13))
        p.drawLine(pt(10, 13), pt(4, 12))
    elif name == "shield":
        path = QPainterPath()
        path.moveTo(pt(12, 3))
        path.lineTo(pt(19, 6))
        path.lineTo(pt(19, 12))
        path.cubicTo(pt(19, 17), pt(15.5, 20), pt(12, 21))
        path.cubicTo(pt(8.5, 20), pt(5, 17), pt(5, 12))
        path.lineTo(pt(5, 6))
        path.closeSubpath()
        p.drawPath(path)
    elif name == "refresh":
        p.drawArc(rect(5, 5, 14, 14), 35 * 16, 280 * 16)
        p.drawLine(pt(18, 4), pt(19, 9))
        p.drawLine(pt(14, 9), pt(19, 9))
    elif name == "download":
        p.drawLine(pt(12, 4), pt(12, 15))
        p.drawLine(pt(8, 11), pt(12, 15.5))
        p.drawLine(pt(16, 11), pt(12, 15.5))
        p.drawLine(pt(5, 17), pt(5, 20))
        p.drawLine(pt(5, 20), pt(19, 20))
        p.drawLine(pt(19, 20), pt(19, 17))
    else:
        p.drawEllipse(pt(12, 12), 6.0 * u, 6.0 * u)

    p.end()
    return QIcon(pm)


def make_color_dot_icon(hex_color: str = "#38bdf8", size: int = 10) -> QIcon:
    """Desenha um circulo vetorial solido discreto para presets de LED RGB."""
    pm = QPixmap(size, size)
    pm.fill(Qt.transparent)
    p = QPainter(pm)
    p.setRenderHint(QPainter.Antialiasing, True)
    p.setPen(Qt.NoPen)
    p.setBrush(QColor(hex_color))
    margin = 1.0
    p.drawEllipse(QRectF(margin, margin, size - 2 * margin, size - 2 * margin))
    p.end()
    return QIcon(pm)
