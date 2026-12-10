from pathlib import Path


def test_queue_admission_excludes_pending_records_and_checks_worker_health():
    text = (Path(__file__).resolve().parents[1] / "include/ai_job_queue.h").read_text(encoding="utf-8")
    enqueue = text.split("uint32_t enqueue(", 1)[1].split("bool buildResultJson", 1)[0]
    assert "!workerHandle" in enqueue
    assert "findAvailableSlotLocked(now)" in enqueue
    assert enqueue.index("xQueueSend") < enqueue.index("slots[slot] =")
    finding = text.split("static bool resultExpired(", 1)[1].split("void workerLoop(", 1)[0]
    assert "AI_JOB_DONE || job.status == AI_JOB_ERROR" in finding
    assert "ResultRetentionMs" in finding


def test_safe_mode_returns_before_starting_normal_subsystems():
    root = Path(__file__).resolve().parents[1]
    main = (root / "src/main.cpp").read_text(encoding="utf-8")
    setup = main.split("void setup() {", 1)[1].split("void loop() {", 1)[0]
    safe = setup.split("if (safeBootActive) {", 1)[1].split("timers.begin();", 1)[0]
    assert "enableDiagnosticOnly()" in safe and "return;" in safe
    assert "voiceManager.begin()" not in safe and "cameraManager.begin()" not in safe
    loop = main.split("void loop() {", 1)[1]
    assert loop.index("if (safeBootActive) {") < loop.index("timers.takeDue(")
