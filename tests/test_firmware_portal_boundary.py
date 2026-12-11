from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def test_portal_checks_the_socket_interface_before_rendering_or_mutating():
    portal = (ROOT / "include/captive_portal.h").read_text(encoding="utf-8")
    assert "server.client().localIP() == apIp" in portal
    for handler in (
        "void serveSetupPage(WebServer& server)",
        'server.on("/save", HTTP_POST, [this, &server]()',
        'server.on("/api/wifi_scan", HTTP_GET, [this, &server]()',
        'server.on("/setup/password", HTTP_POST, [this, &server]()',
    ):
        assert portal.split(handler, 1)[1].splitlines()[1].strip() == (
            "if (!requireSoftApRequest(server)) return;"
        )


def test_portal_does_not_render_pairing_secrets():
    portal = (ROOT / "include/captive_portal.h").read_text(encoding="utf-8")
    form = portal.split("String buildSetupPage() const", 1)[1].split("public:", 1)[0]
    assert "getDeviceToken()" not in form
    assert "getApPassword()" not in form


def test_factory_password_blocks_wifi_setup_until_serial_authorizes_rotation():
    portal = (ROOT / "include/captive_portal.h").read_text(encoding="utf-8")
    config = (ROOT / "include/nvs_config.h").read_text(encoding="utf-8")
    assert 'if (apPassword.length() < 8) apPassword = "12345678";' in config
    rotation = portal.split('server.on("/setup/password"', 1)[1].split("});", 1)[0]
    assert rotation.index('server.arg("code") != apSetupCode') < rotation.index("nvs.saveApPassword")
    assert rotation.index("nvs.saveApPassword") < rotation.index("restartWithNewPassword = true")
    save = portal.split('server.on("/save"', 1)[1].split("});", 1)[0]
    assert save.index("nvs.needsApPasswordChange()") < save.index("nvs.stageWifi(")


def test_wifi_trial_persists_after_connection_and_swaps_live_profiles_after_storage():
    config = (ROOT / "include/nvs_config.h").read_text(encoding="utf-8")
    trial = config.split("void maintainWifiTrial", 1)[1].split("String geminiKey", 1)[0]
    assert trial.index("isWifiConnected() && WiFi.SSID() == pendingWifi.ssid") < trial.index(
        "rememberWifiProfile(pendingWifi"
    )
    assert 'wifiConfigResult = "connection_failed"' in trial
    assert "beginNextWifiProfile();" in trial
    publish = config.split("bool rememberWifiProfile", 1)[1].split("void maintainWifiTrial", 1)[0]
    assert publish.index("persistWifiProfiles(profiles, count)") < publish.index(
        "wifiProfiles[i] = profiles[i]"
    )
