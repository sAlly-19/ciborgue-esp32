from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def test_portal_checks_the_socket_interface_before_rendering_or_mutating():
    portal = (ROOT / "include/captive_portal.h").read_text(encoding="utf-8")
    assert "server.client().localIP() == apIp" in portal
    for handler in (
        "void serveSetupPage(WebServer& server)",
        'server.on("/save", HTTP_POST, [this, &server]()',
        'server.on("/api/wifi_scan", HTTP_GET, [this, &server]()',
    ):
        assert portal.split(handler, 1)[1].splitlines()[1].strip() == (
            "if (!requireSoftApRequest(server)) return;"
        )


def test_portal_does_not_render_pairing_secrets():
    portal = (ROOT / "include/captive_portal.h").read_text(encoding="utf-8")
    form = portal.split("String buildSetupPage() const", 1)[1].split("public:", 1)[0]
    assert "getDeviceToken()" not in form
    assert "getApPassword()" not in form
