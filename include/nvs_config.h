#ifndef CIBORGUE_NVS_CONFIG_H
#define CIBORGUE_NVS_CONFIG_H

#include <Arduino.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <esp_system.h>
#include <lwip/dns.h>
#include <lwip/ip_addr.h>
#include <time.h>
#include "config.h"
#include "robot_types.h"
#include "state_storage.h"

class NvsConfigManager {
private:
    Preferences prefs;
    String wifiSsid;
    String wifiPass;
    struct WifiProfile { String ssid; String password; };
    static constexpr size_t wifiProfileCapacity = 5;
    WifiProfile wifiProfiles[wifiProfileCapacity];
    size_t wifiProfileCount = 0;
    size_t nextWifiProfile = 0;
    WifiProfile pendingWifi;
    String pendingReplacement;
    uint32_t wifiStageAt = 0;
    bool wifiTrialStarted = false;
    const char* wifiConfigResult = "idle";

    bool persistWifiProfiles(const WifiProfile* profiles, size_t count) {
        JsonDocument doc;
        JsonArray list = doc.to<JsonArray>();
        for (size_t i = 0; i < count; ++i) {
            JsonObject item = list.add<JsonObject>();
            item["ssid"] = profiles[i].ssid;
            item["password"] = profiles[i].password;
        }
        return storeStateJson("ciborgue", "wifi_profiles", doc);
    }

    void loadWifiProfiles() {
        JsonDocument doc;
        if (!deserializeJson(doc, prefs.getString("wifi_profiles", ""))) {
            for (JsonObjectConst item : doc.as<JsonArrayConst>()) {
                if (wifiProfileCount == wifiProfileCapacity) break;
                const String ssid = item["ssid"] | "";
                if (ssid.isEmpty()) continue;
                wifiProfiles[wifiProfileCount++] = {ssid, item["password"] | ""};
            }
        }
        if (!wifiProfileCount && wifiSsid.length()) {
            wifiProfiles[wifiProfileCount++] = {wifiSsid, wifiPass};
        }
        if (wifiProfileCount) {
            wifiSsid = wifiProfiles[0].ssid;
            wifiPass = wifiProfiles[0].password;
        }
    }

    int findWifiProfile(const String& ssid) const {
        for (size_t i = 0; i < wifiProfileCount; ++i) {
            if (wifiProfiles[i].ssid == ssid) return static_cast<int>(i);
        }
        return -1;
    }

    void beginNextWifiProfile() {
        if (!wifiProfileCount) return;
        const WifiProfile& profile = wifiProfiles[nextWifiProfile];
        nextWifiProfile = (nextWifiProfile + 1) % wifiProfileCount;
        WiFi.setAutoReconnect(false);
        WiFi.begin(profile.ssid.c_str(), profile.password.c_str());
    }

    bool rememberWifiProfile(const WifiProfile& profile, int replacedIndex) {
        WifiProfile profiles[wifiProfileCapacity];
        size_t count = 1;
        profiles[0] = profile;
        for (size_t i = 0; i < wifiProfileCount && count < wifiProfileCapacity; ++i) {
            if (static_cast<int>(i) != replacedIndex && wifiProfiles[i].ssid != profile.ssid) {
                profiles[count++] = wifiProfiles[i];
            }
        }
        if (!persistWifiProfiles(profiles, count)) return false;
        for (size_t i = 0; i < count; ++i) wifiProfiles[i] = profiles[i];
        wifiProfileCount = count;
        wifiSsid = profile.ssid;
        wifiPass = profile.password;
        nextWifiProfile = 0;
        return true;
    }

    void maintainWifiTrial(uint32_t now) {
        if (!wifiTrialStarted) {
            if (now - wifiStageAt < 1000UL) return;
            wifiStageAt = now;
            wifiTrialStarted = true;
            staProbeStopAt = 0;
            WiFi.persistent(false);
            WiFi.setAutoReconnect(false);
            WiFi.disconnect(false, false);
            WiFi.mode(portalActiveFlag ? WIFI_AP_STA : WIFI_STA);
            WiFi.begin(pendingWifi.ssid.c_str(), pendingWifi.password.c_str());
            return;
        }
        if (isWifiConnected() && WiFi.SSID() == pendingWifi.ssid) {
            wifiConfigResult = rememberWifiProfile(pendingWifi, findWifiProfile(pendingReplacement))
                ? "saved" : "storage_error";
        } else if (now - wifiStageAt >= WIFI_BOOT_CONNECT_TIMEOUT_MS) {
            wifiConfigResult = "connection_failed";
        } else {
            return;
        }
        pendingWifi = WifiProfile{};
        pendingReplacement = "";
        wifiTrialStarted = false;
        lastWifiConnected = false;
        lastWifiAttempt = now;
        if (strcmp(wifiConfigResult, "saved") != 0) {
            WiFi.disconnect(false, false);
            nextWifiProfile = 0;
            beginNextWifiProfile();
        }
        Serial.printf("EVT:WIFI_CONFIG=%s\n", wifiConfigResult);
    }

    String geminiKey;
    String defaultCity;

    uint8_t tftBrightness = TFT_AWAKE_BRIGHTNESS;
    bool bleEnabled = false;
    uint8_t sfxVolume       = 75;
    bool    sfxMuted        = false;
    bool    sfxIdleEnabled  = true;
    bool    fastPathEnabled = true;
    bool    micVadEnabled   = true;
    uint16_t micVadThreshold = VOICE_VAD_DEFAULT_THRESH;
    uint8_t wakeThresholdPct = VOICE_WAKE_DEFAULT_THRESH_PCT;
    String  ttsVoice        = GEMINI_TTS_DEFAULT_VOICE;
    String  deviceId        = "";
    String  deviceName      = "Ciborgue";
    String  deviceRoom      = "LAN";
    String  meshKey         = "";
    String  deviceToken     = "";
    String  apPassword      = "";

    static String generateRandomHex(size_t hexChars) {
        static const char HEX_DIGITS[] = "0123456789abcdef";
        String out;
        out.reserve(hexChars);
        for (size_t i = 0; i < hexChars; ++i) {
            out += HEX_DIGITS[esp_random() & 0x0FU];
        }
        return out;
    }

    bool ntpConfigured          = false;
    bool portalActiveFlag       = false;
    bool portalManualFlag       = false;
    bool scanInProgress         = false;
    bool apiReachable           = true;
    bool lastWifiConnected      = false;
    bool pendingTransition      = false;
    bool transitionNowConnected = false;

    unsigned long lastWifiAttempt = 0;
    unsigned long backoffMs       = 10000UL;
    unsigned long staProbeStopAt  = 0;

public:
    void begin() {
        uint64_t mac = ESP.getEfuseMac();
        uint32_t low24 = (uint32_t)((mac >> 24) ^ mac) & 0xFFFFFFUL;
        char idBuf[16];
        snprintf(idBuf, sizeof(idBuf), "esp-%06lx", (unsigned long)low24);
        deviceId = String(idBuf);

        prefs.begin("ciborgue", false);
        wifiSsid        = prefs.getString("wifi_ssid", "");
        wifiPass        = prefs.getString("wifi_pass", "");
        loadWifiProfiles();
        WiFi.persistent(false);
        geminiKey       = prefs.getString("gemini_key", "");
        defaultCity     = prefs.getString("city", "Sao Paulo");
        tftBrightness   = prefs.getUChar("tft_bri", TFT_AWAKE_BRIGHTNESS);
        bleEnabled      = prefs.getBool("ble_enabled", false);
        sfxVolume       = (uint8_t)constrain((int)prefs.getUChar("sfx_vol", 75), 0, 100);
        sfxMuted        = prefs.getBool("sfx_mute", false);
        sfxIdleEnabled  = prefs.getBool("sfx_idle", true);
        fastPathEnabled = prefs.getBool("fast_path", true);
        micVadEnabled   = prefs.getBool("mic_vad", true);
        micVadThreshold = (uint16_t)constrain((int)prefs.getUShort("mic_thresh", VOICE_VAD_DEFAULT_THRESH), 150, 4000);
        wakeThresholdPct = (uint8_t)constrain((int)prefs.getUChar("wake_thresh", VOICE_WAKE_DEFAULT_THRESH_PCT), 50, 95);
        ttsVoice        = prefs.getString("tts_voice", GEMINI_TTS_DEFAULT_VOICE);
        ttsVoice.trim();
        if (ttsVoice.length() == 0) ttsVoice = GEMINI_TTS_DEFAULT_VOICE;
        deviceName      = prefs.getString("dev_name", "Ciborgue");
        deviceRoom      = prefs.getString("dev_room", "LAN");
        meshKey         = prefs.getString("mesh_key", "");
        deviceToken     = prefs.getString("api_token", "");
        apPassword      = prefs.getString("ap_pass", "");
        deviceName.trim();
        deviceRoom.trim();
        meshKey.trim();
        deviceToken.trim();
        apPassword.trim();
        if (deviceName.length() == 0) deviceName = "Ciborgue";
        if (deviceRoom.length() == 0) deviceRoom = "LAN";
        if (deviceToken.length() < 16) {
            deviceToken = generateRandomHex(32);
            prefs.putString("api_token", deviceToken);
        }
        if (apPassword.length() < 8) apPassword = "12345678";
        prefs.end();
    }

    const char* stageWifi(const String& ssid, const String& password, const String& replace = "") {
        if (pendingWifi.ssid.length()) return "busy";
        if (!ssid.length() || ssid.length() > 32 || password.length() > 64) return "invalid";
        if (findWifiProfile(ssid) < 0 && wifiProfileCount == wifiProfileCapacity &&
            findWifiProfile(replace) < 0) return "choose_profile";
        pendingWifi = {ssid, password};
        pendingReplacement = findWifiProfile(ssid) >= 0 ? "" : replace;
        wifiStageAt = millis();
        wifiConfigResult = "pending";
        return nullptr;
    }

    const char* getWifiConfigResult() const { return wifiConfigResult; }

    void listWifiProfiles(JsonArray list) const {
        for (size_t i = 0; i < wifiProfileCount; ++i) list.add(wifiProfiles[i].ssid);
    }

    void saveGeminiKey(const String& key) {
        geminiKey = key;
        geminiKey.trim();
        prefs.begin("ciborgue", false);
        prefs.putString("gemini_key", geminiKey);
        prefs.end();
    }

    void saveDefaultCity(const String& city) {
        defaultCity = city;
        defaultCity.trim();
        prefs.begin("ciborgue", false);
        prefs.putString("city", defaultCity);
        prefs.end();
    }

    void saveTftBrightness(uint8_t level) {
        if (tftBrightness == level) return;
        tftBrightness = level;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putUChar("tft_bri", level);
        prefs.end();
    }

    void saveBleEnabled(bool enabled) {
        if (bleEnabled == enabled) return;
        bleEnabled = enabled;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putBool("ble_enabled", enabled);
        prefs.end();
    }

    uint8_t getTftBrightness() const { return tftBrightness; }
    bool isBleEnabled() const { return bleEnabled; }

    void saveSfxVolume(int vol) {
        sfxVolume = (uint8_t)constrain(vol, 0, 100);
        prefs.begin("ciborgue", false);
        prefs.putUChar("sfx_vol", sfxVolume);
        prefs.end();
    }

    void saveSfxMuted(bool muted) {
        sfxMuted = muted;
        prefs.begin("ciborgue", false);
        prefs.putBool("sfx_mute", sfxMuted);
        prefs.end();
    }

    void saveSfxIdleEnabled(bool enabled) {
        sfxIdleEnabled = enabled;
        prefs.begin("ciborgue", false);
        prefs.putBool("sfx_idle", sfxIdleEnabled);
        prefs.end();
    }

    void saveFastPathEnabled(bool enabled) {
        fastPathEnabled = enabled;
        prefs.begin("ciborgue", false);
        prefs.putBool("fast_path", fastPathEnabled);
        prefs.end();
    }

    void saveMicVadEnabled(bool enabled) {
        if (micVadEnabled == enabled) return;
        micVadEnabled = enabled;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putBool("mic_vad", micVadEnabled);
        prefs.end();
    }

    void saveMicVadThreshold(int thresh) {
        uint16_t clamped = (uint16_t)constrain(thresh, 150, 4000);
        if (micVadThreshold == clamped) return;
        micVadThreshold = clamped;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putUShort("mic_thresh", micVadThreshold);
        prefs.end();
    }

    void saveWakeThresholdPct(int pct) {
        uint8_t clamped = (uint8_t)constrain(pct, 50, 95);
        if (wakeThresholdPct == clamped) return;
        wakeThresholdPct = clamped;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putUChar("wake_thresh", wakeThresholdPct);
        prefs.end();
    }

    void saveTtsVoice(const String& voice) {
        String clean = voice;
        clean.trim();
        if (clean.length() > 24) clean = clean.substring(0, 24);
        if (clean.length() == 0) clean = GEMINI_TTS_DEFAULT_VOICE;
        if (ttsVoice == clean) return;
        ttsVoice = clean;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putString("tts_voice", ttsVoice);
        prefs.end();
    }

    void saveIdentity(const String& name, const String& room) {
        String cleanName = name;
        String cleanRoom = room;
        cleanName.trim();
        cleanRoom.trim();
        if (cleanName.length() > 32) cleanName = cleanName.substring(0, 32);
        if (cleanRoom.length() > 32) cleanRoom = cleanRoom.substring(0, 32);
        if (cleanName.length() == 0) cleanName = "Ciborgue";
        if (cleanRoom.length() == 0) cleanRoom = "LAN";
        deviceName = cleanName;
        deviceRoom = cleanRoom;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putString("dev_name", deviceName);
        prefs.putString("dev_room", deviceRoom);
        prefs.end();
    }

    void saveMeshKey(const String& key) {
        String cleanKey = key;
        cleanKey.trim();
        if (cleanKey.length() > 64) cleanKey = cleanKey.substring(0, 64);
        meshKey = cleanKey;
        if (!prefs.begin("ciborgue", false)) return;
        prefs.putString("mesh_key", meshKey);
        prefs.end();
    }

    String getWifiSsid() const      { return wifiSsid; }
    String getGeminiKey() const     { return geminiKey; }
    String getDefaultCity() const   { return defaultCity; }
    uint8_t getSfxVolume() const    { return sfxVolume; }
    bool isSfxMuted() const         { return sfxMuted; }
    bool isSfxIdleEnabled() const   { return sfxIdleEnabled; }
    bool isFastPathEnabled() const  { return fastPathEnabled; }
    bool isMicVadEnabled() const    { return micVadEnabled; }
    uint16_t getMicVadThreshold() const { return micVadThreshold; }
    uint8_t getWakeThresholdPct() const { return wakeThresholdPct; }
    float getWakeThreshold() const      { return (float)wakeThresholdPct / 100.0f; }
    String getTtsVoice() const      { return ttsVoice; }
    String getDeviceId() const      { return deviceId; }
    String getDeviceName() const    { return deviceName; }
    String getDeviceRoom() const    { return deviceRoom; }
    String getMeshKey() const       { return meshKey; }
    String getDeviceToken() const   { return deviceToken; }
    bool needsApPasswordChange() const { return apPassword == "12345678"; }

    bool saveApPassword(const String& password) {
        if (password.length() < 8 || password.length() > 63 || password == "12345678") return false;
        for (size_t i = 0; i < password.length(); ++i) {
            if (password[i] < '!' || password[i] > '~') return false;
        }
        Preferences storage;
        if (!storage.begin("ciborgue", false)) return false;
        const bool saved = storage.putString("ap_pass", password) == password.length();
        storage.end();
        if (saved) apPassword = password;
        return saved;
    }

    String getApPassword() const    { return apPassword; }

    String rotateDeviceToken() {
        deviceToken = generateRandomHex(32);
        if (prefs.begin("ciborgue", false)) {
            prefs.putString("api_token", deviceToken);
            prefs.end();
        }
        return deviceToken;
    }

    static bool constantTimeEquals(const String& a, const String& b) {
        const size_t la = a.length();
        const size_t lb = b.length();
        const size_t maxLen = (la > lb) ? la : lb;
        uint8_t diff = (uint8_t)((la != lb) ? 1 : 0);
        for (size_t i = 0; i < maxLen; ++i) {
            uint8_t ca = (i < la) ? (uint8_t)a[i] : 0;
            uint8_t cb = (i < lb) ? (uint8_t)b[i] : 0;
            diff |= (uint8_t)(ca ^ cb);
        }
        return diff == 0 && la > 0;
    }

    bool validateBearerToken(const String& authHeader) const {
        if (deviceToken.length() == 0) return false;
        String h = authHeader;
        h.trim();
        if (h.length() <= 7) return false;
        String prefix = h.substring(0, 7);
        prefix.toLowerCase();
        if (prefix != "bearer ") return false;
        String provided = h.substring(7);
        provided.trim();
        return constantTimeEquals(provided, deviceToken);
    }

    bool hasWifiCredentials() const { return wifiSsid.length() > 0; }
    bool hasGeminiKey() const       { return geminiKey.length() > 10; }
    bool isWifiConnected() const    { return WiFi.status() == WL_CONNECTED; }
    bool isPortalActive() const     { return portalActiveFlag; }
    bool isApiReachable() const     { return apiReachable; }

    void setPortalActive(bool v)    { portalActiveFlag = v; }
    void setPortalManual(bool v)    { portalManualFlag = v; }
    void setScanInProgress(bool v)  { scanInProgress = v; }
    void setApiReachable(bool v)    { apiReachable = v; }

    void stopStaScanning() {
        staProbeStopAt = 0;
        WiFi.setAutoReconnect(false);
        WiFi.disconnect(false, false);
    }

    NetMode getNetMode() const {
        if (portalActiveFlag) return NET_PORTAL_AP;
        if (!isWifiConnected()) return NET_OFFLINE;
        return apiReachable ? NET_ONLINE : NET_WIFI_ONLY;
    }

    void triggerAsyncReconnect() {
        if (!hasWifiCredentials()) return;
        backoffMs = 10000UL;
        staProbeStopAt = 0;
        lastWifiAttempt = millis();
        WiFi.mode(portalActiveFlag ? WIFI_AP_STA : WIFI_STA);
        nextWifiProfile = 0;
        beginNextWifiProfile();
    }

    void applyPublicDns() {
        ip_addr_t dns0 = IPADDR4_INIT_BYTES(8, 8, 8, 8);
        ip_addr_t dns1 = IPADDR4_INIT_BYTES(1, 1, 1, 1);
        dns_setserver(0, &dns0);
        dns_setserver(1, &dns1);
    }

    bool connectWifi(unsigned long timeoutMs = WIFI_BOOT_CONNECT_TIMEOUT_MS) {
        if (!hasWifiCredentials()) {
            Serial.println("EVT:LOG=Sem credenciais Wi-Fi salvas na NVS.");
            return false;
        }
        WiFi.mode(portalActiveFlag ? WIFI_AP_STA : WIFI_STA);
        nextWifiProfile = 0;
        for (size_t tried = 0; tried < wifiProfileCount && !isWifiConnected(); ++tried) {
            beginNextWifiProfile();
            const auto start = millis();
            while (!isWifiConnected() && millis() - start < timeoutMs) delay(150);
        }

        if (WiFi.status() == WL_CONNECTED) {
            backoffMs = 10000UL;
            lastWifiConnected = true;
            apiReachable = true;
            applyPublicDns();
            if (!bleEnabled) {
                WiFi.setSleep(WIFI_PS_NONE);
            }
            Serial.printf("EVT:LOG=Wi-Fi conectado! IP: %s (RSSI: %d dBm, DNS=%s/%s)\n",
                          WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                          WiFi.dnsIP(0).toString().c_str(), WiFi.dnsIP(1).toString().c_str());
            syncNtpTime();
            return true;
        } else {
            lastWifiConnected = false;
            lastWifiAttempt = millis();
            Serial.println("EVT:LOG=Falha ao conectar ao Wi-Fi (verifique SSID/Senha).");
            return false;
        }
    }

    void syncNtpTime() {
        if (WiFi.status() == WL_CONNECTED) {
            configTime(GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC, NTP_SERVER_1, NTP_SERVER_2);
            ntpConfigured = true;
        }
    }

    bool consumeWifiTransition(bool& nowConnected) {
        if (!pendingTransition) return false;
        pendingTransition = false;
        nowConnected = transitionNowConnected;
        return true;
    }

    void loopMaintainWifi() {
        if (pendingWifi.ssid.length()) {
            maintainWifiTrial(millis());
            return;
        }
        bool connectedNow = (WiFi.status() == WL_CONNECTED);
        if (connectedNow != lastWifiConnected) {
            lastWifiConnected = connectedNow;
            pendingTransition = true;
            transitionNowConnected = connectedNow;
            if (connectedNow) {
                backoffMs = 10000UL;
                apiReachable = true;
                applyPublicDns();
                if (!bleEnabled) {
                    WiFi.setSleep(WIFI_PS_NONE);
                }
                syncNtpTime();
            }
        }

        if (connectedNow) {
            const String connectedSsid = WiFi.SSID();
            const int index = findWifiProfile(connectedSsid);
            if (index > 0 && wifiSsid != connectedSsid) {
                const WifiProfile profile = wifiProfiles[index];
                if (!rememberWifiProfile(profile, index)) {
                    Serial.println("EVT:WIFI_CONFIG=storage_error");
                    wifiSsid = profile.ssid;
                    wifiPass = profile.password;
                }
            }
            staProbeStopAt = 0;
            if (!ntpConfigured) syncNtpTime();
            return;
        }

        if (staProbeStopAt > 0 && (long)(millis() - staProbeStopAt) >= 0) {
            stopStaScanning();
            if (portalActiveFlag && !isWifiConnected()) {
                WiFi.mode(WIFI_AP);
            }
        }

        if (hasWifiCredentials() && !scanInProgress) {
            unsigned long now = millis();
            if (portalActiveFlag) {
                // Nunca varre canais STA enquanto houver cliente no SoftAP (e dá cooldown de 2 min) ou em portal manual
                if (WiFi.softAPgetStationNum() > 0) {
                    lastWifiAttempt = now;
                    return;
                }
                if (portalManualFlag) {
                    return;
                }
                if (now - lastWifiAttempt >= 120000UL) {
                    lastWifiAttempt = now;
                    if (WiFi.getMode() != WIFI_AP_STA) WiFi.mode(WIFI_AP_STA);
                    beginNextWifiProfile();
                    staProbeStopAt = now + 6000UL;
                }
            } else if (now - lastWifiAttempt >= backoffMs) {
                lastWifiAttempt = now;
                if (WiFi.getMode() != WIFI_STA) {
                    WiFi.mode(WIFI_STA);
                }
                beginNextWifiProfile();
                backoffMs = min(60000UL, backoffMs * 2UL);
            }
        }
    }
};

#endif // CIBORGUE_NVS_CONFIG_H
