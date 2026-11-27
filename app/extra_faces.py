"""Additional faces shared by the Qt renderer and the ESP32 asset generator."""

from PySide6.QtCore import QRectF, Qt
from PySide6.QtGui import QPainterPath, QPen


# Each entry pairs eye geometry with mouth strokes in logical display pixels.
# Mouth commands are move, line, quadratic, cubic, ellipse and close.
EXTRA_FACES = {
    "CONFUSED": ("Confuso", dict(lh_scale=.92, rh_scale=.55, gaze_x=-4, tilt=-4),
                 "M -20 3 Q -14 -9 -7 0 Q 0 9 7 0 Q 14 -8 20 1"),
    "SUSPICIOUS": ("Desconfiado", dict(lh_scale=.38, rh_scale=.44, gaze_x=-17, tilt=-3),
                    "M -7 2 L 18 -5"),
    "PROUD": ("Orgulhoso", dict(lh_scale=.54, rh_scale=.54, gaze_y=-8, bot_arc=.65),
              "M -24 -5 Q 0 22 24 -5"),
    "RELIEVED": ("Aliviado", dict(lh_scale=.22, rh_scale=.22, gaze_y=6, bot_arc=.9),
                 "E -12 -5 15 10 M 7 -2 L 19 -6 M 8 2 L 20 4"),
    "FRUSTRATED": ("Frustrado", dict(lh_scale=.27, rh_scale=.77, tilt=-5, shake_amp=1.5),
                   "M -17 6 L 15 -5 L 17 5 L -17 6 Z M 0 1 L 0 6 M 8 -2 L 9 5"),
    "DISAPPOINTED": ("Decepcionado", dict(lh_scale=.57, rh_scale=.57, gaze_y=14),
                      "M -10 5 L 10 5"),
    "EXCITED": ("Entusiasmado", dict(w_scale=.88, lh_scale=1.09, rh_scale=1.09, gaze_y=-7, bot_arc=.25),
                 "M -13 -11 L 13 -11 Q 13 13 0 16 Q -13 13 -13 -11 Z"),
    "FOCUSED": ("Focado", dict(w_scale=.75, lh_scale=.68, rh_scale=.68, l_top_l=0.225, r_top_r=0.225),
                 "M -15 0 L 15 0"),
    "PENSIVE": ("Pensativo", dict(lh_scale=.77, rh_scale=.83, gaze_x=12, gaze_y=-14, tilt=3),
                "M -19 5 Q -12 -1 -4 1"),
    "SKEPTICAL": ("Cético", dict(lh_scale=.32, rh_scale=.56, gaze_x=-12, tilt=2,
                                 l_top_l=.28, l_top_r=.28, r_top_l=.04, r_top_r=.32),
                  "M -21 4 L 16 0 Q 20 0 22 -4"),
    "IMPATIENT": ("Impaciente", dict(lh_scale=.77, rh_scale=.42, gaze_x=15),
                   "M -25 1 Q 0 5 25 1"),
    "BOTHERED": ("Incomodado", dict(lh_scale=.25, rh_scale=.57, gaze_x=-8, tilt=5),
                  "M -15 7 Q -11 -13 13 -5 Q 20 -4 13 4 Q 3 -1 -15 7 Z"),
    "DETERMINED": ("Determinado", dict(lh_scale=.76, rh_scale=.76, l_top_r=0.35, r_top_l=0.35),
                    "M -18 1 Q 0 13 18 -4"),
    "WORRIED": ("Preocupado", dict(w_scale=.89, lh_scale=.84, rh_scale=.84, l_top_l=0.375, r_top_r=0.375),
                 "M -12 7 Q 0 -12 12 7"),
    "NERVOUS": ("Nervoso", dict(w_scale=.88, lh_scale=1.04, rh_scale=1.04, shake_amp=1.3),
                 "M -18 -5 L 18 -5 L 18 7 L -18 7 Z M -9 -5 L -9 7 M 0 -5 L 0 7 M 9 -5 L 9 7"),
    "TOUCHED": ("Comovido", dict(lh_scale=.88, rh_scale=.88, l_top_l=0.225, r_top_r=0.225, blush_alpha=.5),
                 "M -14 0 Q 0 14 14 0 M -27 -12 Q -35 0 -27 1 Q -20 0 -27 -12 Z"),
    "AWESTRUCK": ("Admirado", dict(w_scale=.92, lh_scale=.92, rh_scale=.92, gaze_y=-18),
                   "E -8 -5 16 10"),
    "LAUGHING_HARD": ("Rindo muito", dict(lh_scale=.24, rh_scale=.24, bot_arc=1, gaze_y=-6, shake_amp=1),
                      "M -25 -9 L 25 -9 Q 19 17 0 17 Q -19 17 -25 -9 Z"),
    "HOLDING_LAUGH": ("Segurando o riso", dict(lh_scale=.28, rh_scale=.37, bot_arc=.85, blush_alpha=.5),
                       "M -9 0 Q 0 4 9 0 M -18 -7 Q -28 0 -18 7 M 18 -7 Q 28 0 18 7"),
    "DEFIANT": ("Desafiador", dict(lh_scale=.8, rh_scale=.53, l_top_r=0.4, r_top_l=0.25, tilt=4),
                 "M -14 4 Q -1 -10 13 2 Q 17 9 5 10"),
    "SERENE": ("Sereno", dict(lh_scale=.19, rh_scale=.19, bot_arc=.8, gaze_y=2),
                "M -9 2 Q 0 9 9 2"),
    "PERPLEXED": ("Perplexo", dict(w_scale=.89, lh_scale=1.16, rh_scale=.69, gaze_y=-8, tilt=-6),
                   "M 6 -5 Q 14 -12 21 -3 Q 24 8 14 10 Q 5 7 6 -5 Z"),
    "INDIGNANT": ("Indignado", dict(lh_scale=.85, rh_scale=.85, l_top_r=0.55, r_top_l=0.55),
                   "M -17 9 Q 0 -20 17 9 Z"),
    "YAWNING": ("Bocejando", dict(lh_scale=.17, rh_scale=.17, bot_arc=.55, gaze_y=7),
                 "E -13 -15 26 31"),
    "BLOWING": ("Soprando", dict(lh_scale=.8, rh_scale=.8, gaze_x=8),
                 "M -13 -7 Q 2 -9 -5 0 Q 4 7 -13 8 M 3 -4 L 20 -10 M 4 0 L 23 0 M 3 5 L 20 11"),
    "WHISTLING": ("Assobiando", dict(lh_scale=.78, rh_scale=.25, gaze_y=-5, tilt=3),
                   "E 1 -4 11 11"),
    "TONGUE_OUT": ("De língua", dict(lh_scale=.86, rh_scale=.86, gaze_y=-3),
                    "M -17 -5 L 17 -5 M -7 -5 L -7 5 Q -1 16 7 7 L 7 -5 M 0 -4 L 0 5"),
    "PEEKING": ("Espiando", dict(w_scale=.73, lh_scale=.73, rh_scale=.88, gaze_x=25, tilt=-4),
                 "M 9 2 L 17 2"),
    "BITING_LIP": ("Mordendo o lábio", dict(lh_scale=.62, rh_scale=.76, gaze_x=6, tilt=2),
                   "M -17 5 L 10 -4 Q 18 -4 18 2 L 11 5 L -17 5 M 7 -2 L 7 4 M 12 -4 L 12 4"),
}

# Keep the palette identical in the simulator, generated firmware and app.
EXTRA_FACE_COLORS = {
    "CONFUSED": "#c6a2ff", "SUSPICIOUS": "#a6d67e", "PROUD": "#ffcb68",
    "RELIEVED": "#8be5bd", "FRUSTRATED": "#f87763", "DISAPPOINTED": "#829ecf",
    "EXCITED": "#ffe36e", "FOCUSED": "#65c9ff", "PENSIVE": "#b6a9f2",
    "SKEPTICAL": "#9eb8cd", "IMPATIENT": "#ffb365", "BOTHERED": "#d1bb78",
    "DETERMINED": "#ff8f60", "WORRIED": "#91c6ed", "NERVOUS": "#d6a3ef",
    "TOUCHED": "#ff9fb4", "AWESTRUCK": "#f9e29f", "LAUGHING_HARD": "#f8d24f",
    "HOLDING_LAUGH": "#f7a8d8", "DEFIANT": "#fb737d", "SERENE": "#a0e1d6",
    "PERPLEXED": "#d286ff", "INDIGNANT": "#ff6855", "YAWNING": "#9f9fed",
    "BLOWING": "#84dbfa", "WHISTLING": "#88dcae", "TONGUE_OUT": "#ff82a3",
    "PEEKING": "#b8e072", "BITING_LIP": "#f0a599",
}


def draw_extra_mouth(painter, key, cx, cy, color):
    path = QPainterPath()
    commands = EXTRA_FACES[key][2].split()
    counts = {"M": 2, "L": 2, "Q": 4, "C": 6, "E": 4, "Z": 0}
    index = 0
    while index < len(commands):
        command = commands[index]
        count = counts[command]
        points = list(map(float, commands[index + 1:index + 1 + count]))
        index += count + 1
        if command == "E":
            x, y, width, height = points
            path.addEllipse(QRectF(cx + x, cy + y, width, height))
        elif command == "Z":
            path.closeSubpath()
        else:
            absolute = [value + (cx if i % 2 == 0 else cy) for i, value in enumerate(points)]
            if command == "M":
                path.moveTo(*absolute)
            elif command == "L":
                path.lineTo(*absolute)
            elif command == "Q":
                path.quadTo(*absolute)
            else:
                path.cubicTo(*absolute)
    painter.setBrush(Qt.NoBrush)
    painter.setPen(QPen(color, 3.0, Qt.SolidLine, Qt.RoundCap, Qt.RoundJoin))
    painter.drawPath(path)
