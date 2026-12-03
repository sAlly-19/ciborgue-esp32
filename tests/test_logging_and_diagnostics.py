import json
from pathlib import Path

from app.diagnostics import generate_diagnostic_report
from app.logging_service import StructuredLogger, sanitize_payload, sanitize_text


def test_sanitize_text_masks_secrets_and_paths():
    raw = (
        "Conectando em rtsp://admin:SuperSenha123@192.168.1.50:554/stream1 "
        "com key=AIzaSyDummySecretValue9876543210 e token=abc123xyz em C:\\Users\\alisson.santos\\Desktop"
    )
    clean = sanitize_text(raw)
    assert "SuperSenha123" not in clean
    assert "admin:" not in clean
    assert "AIzaSyDummySecretValue9876543210" not in clean
    assert "abc123xyz" not in clean
    assert "alisson.santos" not in clean
    assert "rtsp://***:***@" in clean
    assert "C:\\Users\\<redacted>" in clean


def test_structured_logger_rotates_and_sanitizes(tmp_path: Path):
    log_path = tmp_path / "app.jsonl"
    logger = StructuredLogger(log_file=log_path, max_bytes=700, backup_count=2)
    try:
        corr = logger.new_corr_id()
        for i in range(12):
            logger.info(
                "camera",
                "probe",
                f"Tentativa {i} em rtsp://user:secret{i}@10.0.0.10/stream1",
                corr_id=corr,
                duration_ms=42.5,
                meta={"password": f"secret{i}", "ip": "10.0.0.10"},
            )
        logger.flush()
    finally:
        logger.shutdown()

    assert log_path.exists()
    text_all = log_path.read_text(encoding="utf-8")
    assert "secret" not in text_all
    assert "***REDACTED***" in text_all
    first_line = json.loads(text_all.splitlines()[0])
    assert {"ts", "level", "app_version", "module", "op", "event", "status", "corr_id", "meta"} <= set(first_line.keys())


def test_diagnostic_report_sanitizes_and_builds_timeline(tmp_path: Path):
    log_path = tmp_path / "diag_log.jsonl"
    logger = StructuredLogger(log_file=log_path)
    try:
        logger.info("serial", "connect", "Porta USB detectada")
        logger.info("camera", "snapshot", "Capturando http://admin:pass999@192.168.1.9/snapshot.jpg")
        logger.error("camera", "vision", "Falha Gemini API key=AIzaSyFakeKey000111222333", status="error")
        logger.flush()

        json_path, txt_path = generate_diagnostic_report(
            state_snapshot={
                "gemini_key": "AIzaSyFakeKey000111222333",
                "wifi_password": "MinhaSenhaWifi",
                "telemetry": {"temp_c": 41.2, "heap_kb": 145},
            },
            logger=logger,
            out_dir=tmp_path / "out",
        )
    finally:
        logger.shutdown()

    assert json_path.exists() and txt_path.exists()
    jtxt = json_path.read_text(encoding="utf-8")
    ttxt = txt_path.read_text(encoding="utf-8")

    for forbidden in ("pass999", "MinhaSenhaWifi", "AIzaSyFakeKey000111222333"):
        assert forbidden not in jtxt
        assert forbidden not in ttxt

    parsed = json.loads(jtxt)
    assert parsed["brand"] == "Café - Sistemas & Softwares"
    assert parsed["summary"]["error_count"] == 1
    assert parsed["summary"]["first_error"]["module"] == "camera"
    assert len(parsed["summary"]["context_before_first_error"]) >= 2
    assert sanitize_payload({"token": "xyz"})["token"] == "***REDACTED***"
