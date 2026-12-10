import math
import array
import threading
import sounddevice as sd


EXPRESSION_SOUNDS = {
    "WHISTLING": "whistle",
    "BLOWING": "blow",
    "RELIEVED": "sigh",
    "LAUGHING_HARD": "laugh",
}

EXTRA_SOUNDS = {
    "whistle": ([(1350, 1820, 0.12), (1770, 1400, 0.14)], 0.04, 0.02, 6, 10),
    "blow": ([(0, 0, 0.32)], 1.0, 0.25, 0, 0),
    "sigh": ([(430, 185, 0.45)], 0.64, 0.25, 4, 8),
    "laugh": ([(560, 430, 0.075), (510, 385, 0.085), (440, 290, 0.12)], 0.0, 0.25, 9, 20),
}


def synthesize_robot_sfx(kind: str, sample_rate: int = 24000, volume: float = 1.0) -> bytes:
    """Gera chirps e bipes musicais expressivos em PCM 16-bit usando síntese FM suave."""
    air, harmonic, vibrato, depth = 0.0, 0.25, 6, 18
    if kind in EXTRA_SOUNDS:
        notes, air, harmonic, vibrato, depth = EXTRA_SOUNDS[kind]
    elif kind == "wake":
        notes = [(520, 780, 0.07), (820, 1280, 0.11)]
    elif kind == "happy":
        notes = [(587, 659, 0.06), (784, 987, 0.06), (1046, 1318, 0.10)]
    elif kind == "love":
        notes = [(523, 659, 0.08), (659, 784, 0.08), (784, 1174, 0.14)]
    elif kind == "sad":
        notes = [(620, 440, 0.14), (430, 290, 0.20)]
    elif kind == "angry":
        notes = [(220, 160, 0.10), (190, 140, 0.14)]
    elif kind == "surprised":
        notes = [(440, 1380, 0.14)]
    elif kind == "wink":
        notes = [(660, 990, 0.06), (990, 1480, 0.09)]
    elif kind == "think":
        notes = [(480, 620, 0.05), (720, 540, 0.05), (640, 860, 0.06)]
    elif kind == "fear":
        notes = [(620, 740, 0.06), (700, 860, 0.06), (780, 660, 0.09)]
    elif kind == "disgust":
        notes = [(340, 210, 0.11), (230, 145, 0.15)]
    elif kind == "contempt":
        notes = [(420, 380, 0.06), (320, 250, 0.09)]
    elif kind == "shame":
        notes = [(760, 620, 0.07), (580, 640, 0.09)]
    elif kind == "despair":
        notes = [(740, 520, 0.12), (500, 340, 0.14), (330, 190, 0.20)]
    elif kind == "malice":
        notes = [(460, 620, 0.06), (540, 760, 0.06), (660, 940, 0.10)]
    else:
        notes = [(600, 880, 0.08)]

    buf = array.array("h")
    amplitude = 6500 * max(0.0, min(1.0, volume))
    for f0, f1, dur in notes:
        n_samples = int(sample_rate * dur)
        phase = 0.0
        noise_seed = 1
        noise = 0.0
        for i in range(n_samples):
            t = i / max(1, n_samples)
            freq = f0 + (f1 - f0) * (t ** 0.85)
            freq += math.sin(t * math.pi * vibrato) * depth
            phase += (2.0 * math.pi * freq) / sample_rate
            env = math.sin(t * math.pi) ** 0.65
            val = math.sin(phase) + harmonic * math.sin(phase * 2.0)
            if air > 0:
                noise_seed = (noise_seed * 1664525 + 1013904223) & 0xFFFFFFFF
                white = (noise_seed >> 16) / 32768.0 - 1.0
                noise += 0.24 * (white - noise)
                val = (1.0 - air) * val + air * 2.0 * noise
            sample = int(max(-32000, min(32000, val * env * amplitude)))
            buf.append(sample)
        for _ in range(int(sample_rate * 0.015)):
            buf.append(0)
    return buf.tobytes()


_SFX_PLAY_LOCK = threading.Lock()


def play_sfx_async(kind: str, volume: float = 1.0):
    """Reproduz efeito sonoro de robô em background sem bloquear a interface."""
    if volume <= 0:
        return

    def _run():
        with _SFX_PLAY_LOCK:
            try:
                pcm = synthesize_robot_sfx(kind, 24000, volume)
                with sd.RawOutputStream(samplerate=24000, channels=1, dtype="int16") as out:
                    out.write(pcm)
            except Exception:
                pass
    threading.Thread(target=_run, daemon=True).start()
