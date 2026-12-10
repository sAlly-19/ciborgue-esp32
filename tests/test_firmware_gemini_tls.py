from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def test_gemini_callers_use_the_verified_sdk_bundle():
    for path in ("gemini_brain.h", "gemini_live_client.h", "voice_manager.h"):
        source = (ROOT / "include" / path).read_text(encoding="utf-8")
        assert "setInsecure(" not in source
        assert "GeminiTlsClient " in source
    tls = (ROOT / "include/gemini_tls.h").read_text(encoding="utf-8")
    assert "_binary_x509_crt_bundle_start" in tls
    assert "setCACertBundle(" in tls
    assert "time(nullptr)" in tls


def test_lan_fingerprint_is_published_only_from_physical_serial():
    source = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")
    setup, loop = source.split("void loop() {", 1)
    assert "CMD:GET_TLS_FINGERPRINT" not in setup
    assert 'line == "CMD:GET_TLS_FINGERPRINT"' in loop
    assert "lanTlsIdentity.sha256Fingerprint()" in loop
    assert "lanTlsIdentity.privateKey()" not in source
