import os
import shlex
import shutil
import subprocess
from pathlib import Path

import pytest


ROOT = Path(__file__).resolve().parents[1]


def test_voice_continuation_uses_capture_and_playback_events():
    voice = (ROOT / "include/voice_manager.h").read_text(encoding="utf-8")
    assert "voiceTurn.openContinuation(" in voice
    assert "voiceTurn.continuationExpired(" in voice
    assert "audio.drainVoiceTx(liveAbortPlayback)" in voice
    assert "micSpeechCandidate" in voice


def test_live_connection_can_report_latency_while_opening():
    voice = (ROOT / "include/voice_manager.h").read_text(encoding="utf-8")
    assert "liveConnectTaskEntry" in voice
    assert "status=slow" in voice
    assert 'failure = "timeout"' in voice


def test_voice_turn_deadline_and_rollover(tmp_path):
    configured = os.environ.get("CIBORGUE_HOST_CXX")
    compiler = shlex.split(configured) if configured else [
        shutil.which("c++") or shutil.which("clang++") or ""
    ]
    if not compiler[0]:
        pytest.skip("C++ host compiler unavailable")

    source = tmp_path / "voice_turn.cpp"
    source.write_text(
        """
#include <assert.h>
#include "voice_turn.h"

int main() {
    VoiceTurn turn;
    const uint32_t window = 8000;
    assert(turn.phase() == VoiceTurn::Rest);
    assert(!turn.acceptsSpeech(100, window));
    turn.enter(VoiceTurn::Reply);
    assert(!turn.continuationExpired(8000, window, false));
    turn.openContinuation(1000);
    assert(!turn.acceptsSpeech(999, window));
    assert(turn.acceptsSpeech(8990, window));
    assert(!turn.acceptsSpeech(9000, window));
    assert(!turn.continuationExpired(8999, window, false));
    assert(!turn.continuationExpired(9000, window, true));
    assert(turn.continuationExpired(9000, window, false));
    assert(turn.awaitingCapture(9000, 8990, window));
    assert(!turn.awaitingCapture(9000, 9000, window));
    assert(!turn.awaitingCapture(9100, 8990, window));
    turn.enter(VoiceTurn::Listening);
    assert(!turn.continuationExpired(9500, window, false));
    turn.openContinuation(0xfffffff0u);
    const uint32_t deadline = uint32_t(0xfffffff0u + window);
    assert(turn.acceptsSpeech(deadline - 1, window));
    assert(!turn.acceptsSpeech(deadline, window));
    assert(turn.continuationExpired(deadline, window, false));
    const VoiceConnectionTiming connection(0xfffffff0u);
    assert(!connection.slow(uint32_t(0xfffffff0u + 1999u)));
    assert(connection.slow(uint32_t(0xfffffff0u + 2000u)));
    assert(!connection.expired(uint32_t(0xfffffff0u + 7999u)));
    assert(connection.expired(uint32_t(0xfffffff0u + 8000u)));
}
""",
        encoding="utf-8",
    )
    program = tmp_path / ("voice_turn.exe" if os.name == "nt" else "voice_turn")
    subprocess.run(
        [*compiler, "-std=c++11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include"),
         str(source), "-o", str(program)],
        check=True,
    )
    subprocess.run([str(program)], check=True)
