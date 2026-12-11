#ifndef CIBORGUE_CAMERA_MANAGER_H
#define CIBORGUE_CAMERA_MANAGER_H

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include "gemini_tls.h"
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <vector>
#include <algorithm>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include "config.h"
#include "robot_types.h"
#include "nvs_config.h"
#include "display_hal.h"
#include "sfx_synth.h"
#include "state_storage.h"

extern void notifyUserActivity();
extern void setRobotEmotion(FaceEmotion newEmotion);
extern void speakOutLoud(const String& text);

struct CameraProfile {
    String id;
    String name;
    String snapshotUrl;
    String mode;
    bool sentinel = false;
};

class CameraManager {
private:
    static bool isAllowedSnapshotUrl(const String& url) {
        const int authorityStart = url.startsWith("http://") ? 7 : url.startsWith("https://") ? 8 : 0;
        if (authorityStart == 0 || url.indexOf('\r') >= 0 || url.indexOf('\n') >= 0 ||
            url.indexOf('\\') >= 0 || url.indexOf('#') >= 0) return false;
        int end = url.indexOf('/', authorityStart);
        if (end < 0) end = url.length();
        const String authority = url.substring(authorityStart, end);
        const int colon = authority.indexOf(':');
        const String host = colon < 0 ? authority : authority.substring(0, colon);
        if (colon >= 0) {
            const String portText = authority.substring(colon + 1);
            if (portText.isEmpty() || portText.length() > 5) return false;
            for (size_t i = 0; i < portText.length(); ++i) {
                if (portText[i] < '0' || portText[i] > '9') return false;
            }
            const long port = portText.toInt();
            if (port < 1 || port > 65535) return false;
        }
        IPAddress ip;
        if (!ip.fromString(host) || ip.toString() != host) return false;
        return ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) ||
               (ip[0] == 192 && ip[1] == 168);
    }

    Preferences prefs;
    NvsConfigManager& nvs;
    DisplayHAL& display;
    SfxSynth& sfx;

    SemaphoreHandle_t mux = nullptr;
    TaskHandle_t fetchTaskHandle = nullptr;
    uint8_t* jpegBuf = nullptr;

    std::vector<CameraProfile> profiles;
    bool viewActive = false;
    uint32_t currentEpoch = 0;
    String activeId = "";
    String activeName = "";
    String activeUrl = "";
    String activeBadge = "AO VIVO";
    String activeCaption = "";
    unsigned long viewUntilMs = 0;
    unsigned long lastFetchMs = 0;
    bool forceFetchNow = false;

    bool sentinelEnabled = false;
    bool patrolEnabled = false;
    int patrolIntervalSec = 10;
    size_t patrolIndex = 0;
    unsigned long lastPatrolMs = 0;

    void lock() const {
        if (mux) xSemaphoreTake(mux, portMAX_DELAY);
    }

    void unlock() const {
        if (mux) xSemaphoreGive(mux);
    }

    bool publishProfilesLocked(std::vector<CameraProfile>& updated) {
        JsonDocument doc;
        JsonArray arr = doc.to<JsonArray>();
        for (const auto& c : updated) {
            JsonObject o = arr.add<JsonObject>();
            o["id"] = c.id;
            o["name"] = c.name;
            o["snapshot_url"] = c.snapshotUrl;
            o["mode"] = c.mode;
            o["sentinel"] = c.sentinel;
        }
        if (!storeStateJson("cib_cam", "profiles", doc)) return false;
        profiles.swap(updated);
        if (viewActive) {
            const auto active = std::find_if(profiles.begin(), profiles.end(), [this](const CameraProfile& camera) {
                return camera.id == activeId && camera.snapshotUrl == activeUrl;
            });
            if (active == profiles.end()) {
                viewActive = false;
                ++currentEpoch;
                activeId = "";
                activeUrl = "";
                display.clearCameraWidget();
            }
        }
        return true;
    }

    void loadProfilesFromNvs() {
        if (!prefs.begin("cib_cam", true)) return;
        String raw = prefs.getString("profiles", "[]");
        prefs.end();

        JsonDocument doc;
        if (deserializeJson(doc, raw) || !doc.is<JsonArray>()) return;

        lock();
        profiles.clear();
        for (JsonObject o : doc.as<JsonArray>()) {
            if ((int)profiles.size() >= CAM_MAX_PROFILES) break;
            CameraProfile p;
            p.id = o["id"] | "";
            p.name = o["name"] | p.id;
            p.snapshotUrl = o["snapshot_url"] | "";
            p.mode = o["mode"] | "BRIDGE";
            p.sentinel = o["sentinel"] | false;
            p.id.trim();
            p.name.trim();
            p.snapshotUrl.trim();
            if (p.id.length() > 0 && p.snapshotUrl.length() > 0) {
                profiles.push_back(p);
            }
        }
        unlock();
    }

    static void emitCamEvent(const char* kind, const String& camName, const String& summary) {
        JsonDocument doc;
        doc["kind"] = kind;
        doc["cam_name"] = camName;
        doc["summary"] = summary;
        String out;
        serializeJson(doc, out);
        Serial.printf("EVT:CAM_EVENT=%s\n", out.c_str());
    }

    static String normalizeMatch(String s) {
        s.toLowerCase();
        s.trim();
        return s;
    }

    bool findProfileLocked(const String& idOrName, CameraProfile& out) const {
        if (profiles.empty()) return false;
        String q = normalizeMatch(idOrName);
        if (q.length() == 0) {
            out = profiles[0];
            return true;
        }
        for (const auto& c : profiles) {
            if (normalizeMatch(c.id) == q) {
                out = c;
                return true;
            }
        }
        for (const auto& c : profiles) {
            if (normalizeMatch(c.name) == q) {
                out = c;
                return true;
            }
        }
        for (const auto& c : profiles) {
            if (normalizeMatch(c.name).indexOf(q) >= 0 || normalizeMatch(c.id).indexOf(q) >= 0) {
                out = c;
                return true;
            }
        }
        return false;
    }

    void fetchWorkerLoop() {
        int consecutiveErrors = 0;
        unsigned long nextAllowedFetchMs = 0;
        uint32_t lastTrackedEpoch = 0;

        while (true) {
            bool active = false;
            bool shouldFetch = false;
            bool timedOut = false;
            uint32_t capturedEpoch = 0;
            String url, name, timedOutName;
            unsigned long now = millis();

            lock();
            if (currentEpoch != lastTrackedEpoch) {
                lastTrackedEpoch = currentEpoch;
                consecutiveErrors = 0;
                nextAllowedFetchMs = 0;
            }
            if (viewActive) {
                if (viewUntilMs > 0 && (long)(now - viewUntilMs) >= 0) {
                    viewActive = false;
                    currentEpoch++;
                    timedOut = true;
                    timedOutName = activeName;
                    display.clearCameraWidget();
                    activeId = "";
                } else if (nvs.isWifiConnected() && activeUrl.length() > 0) {
                    active = true;
                    bool backoffReady = (nextAllowedFetchMs == 0) || ((long)(now - nextAllowedFetchMs) >= 0);
                    if (backoffReady && (forceFetchNow || lastFetchMs == 0 || (now - lastFetchMs) >= CAM_FRAME_INTERVAL_MS)) {
                        shouldFetch = true;
                        forceFetchNow = false;
                        lastFetchMs = now;
                        capturedEpoch = currentEpoch;
                        url = activeUrl;
                        name = activeName;
                    }
                }
            }
            unlock();

            if (timedOut) {
                Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
                emitCamEvent("VISOR_TIMEOUT", timedOutName, "Visor da camera encerrado por tempo.");
                vTaskDelay(pdMS_TO_TICKS(150));
                continue;
            }

            if (!active || !shouldFetch || !jpegBuf) {
                vTaskDelay(pdMS_TO_TICKS(150));
                continue;
            }

            WiFiClient lanClient;
            GeminiTlsClient verifiedClient;
            HTTPClient http;
            http.setReuse(false);
            http.setTimeout(CAM_HTTP_READ_TIMEOUT_MS);
            http.setConnectTimeout(CAM_HTTP_CONNECT_TIMEOUT_MS);
            http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);

            bool decodedThisTick = false;
            String errorMsg = "";

            const bool secure = url.startsWith("https://");
            if (isAllowedSnapshotUrl(url) && (!secure || GeminiTlsClient::clockReady()) &&
                http.begin(secure ? static_cast<WiFiClient&>(verifiedClient) : lanClient, url)) {
                static const char* hdrs[] = {"X-Bridge-Error"};
                http.collectHeaders(hdrs, 1);
                int code = http.GET();
                if (code == HTTP_CODE_OK) {
                    int contentLen = http.getSize();
                    if (contentLen <= 0 || contentLen <= (int)CAM_MAX_JPEG_BYTES) {
                        WiFiClient* stream = http.getStreamPtr();
                        size_t readTotal = 0;
                        unsigned long dlStart = millis();
                        while (http.connected() && readTotal < CAM_MAX_JPEG_BYTES &&
                               (millis() - dlStart) < (unsigned long)CAM_HTTP_READ_TIMEOUT_MS) {
                            size_t avail = stream ? stream->available() : 0;
                            if (avail > 0) {
                                size_t toRead = min(avail, CAM_MAX_JPEG_BYTES - readTotal);
                                int r = stream->readBytes(jpegBuf + readTotal, toRead);
                                if (r > 0) {
                                    readTotal += (size_t)r;
                                }
                                if (contentLen > 0 && (int)readTotal >= contentLen) {
                                    break;
                                }
                            } else {
                                if (contentLen > 0 && (int)readTotal >= contentLen) break;
                                if (!stream || !stream->connected()) break;
                                vTaskDelay(pdMS_TO_TICKS(5));
                            }
                        }

                        const bool validJpegStart = (readTotal >= 4 && jpegBuf[0] == 0xFF && jpegBuf[1] == 0xD8);
                        const bool completeLen = (contentLen > 0)
                            ? ((int)readTotal >= contentLen)
                            : (readTotal < CAM_MAX_JPEG_BYTES ||
                               (jpegBuf[readTotal - 2] == 0xFF && jpegBuf[readTotal - 1] == 0xD9));

                        if (validJpegStart && completeLen) {
                            lock();
                            const bool stillSame = viewActive && currentEpoch == capturedEpoch &&
                                static_cast<long>(millis() - viewUntilMs) < 0;
                            unlock();
                            if (stillSame) {
                                decodedThisTick = display.updateCameraFrame(jpegBuf, readTotal, capturedEpoch);
                                if (!decodedThisTick) errorMsg = "ERRO DECODIFICACAO JPEG";
                            }
                        } else {
                            errorMsg = "FRAME JPEG INCOMPLETO";
                        }
                    } else {
                        errorMsg = String("FRAME > ") + String(CAM_MAX_JPEG_BYTES / 1024) + "KB";
                        Serial.printf("EVT:LOG=[Camera] Frame excedeu %u KB (%d bytes).\n",
                                      (unsigned)(CAM_MAX_JPEG_BYTES / 1024), contentLen);
                    }
                } else {
                    if (code == 503) {
                        String bErr = http.header("X-Bridge-Error");
                        bErr.trim();
                        errorMsg = bErr.length() > 0 ? (String("BRIDGE 503: ") + bErr) : String("BRIDGE 503: SEM FRAME");
                    } else if (code == 401) {
                        errorMsg = "BRIDGE 401: TOKEN INVALIDO";
                    } else if (code == -11) {
                        errorMsg = "TIMEOUT BRIDGE (-11)";
                    } else if (code < 0) {
                        errorMsg = String("FALHA REDE (") + String(code) + ")";
                    } else {
                        errorMsg = String("ERRO HTTP ") + String(code);
                    }
                    Serial.printf("EVT:LOG=[Camera] Falha HTTP %d (%s) ao baixar frame de '%s'.\n",
                                  code, errorMsg.c_str(), name.c_str());
                }
                http.end();
            } else {
                errorMsg = "FALHA CONEXAO CAMERA";
            }

            if (decodedThisTick) {
                consecutiveErrors = 0;
                nextAllowedFetchMs = 0;
            } else if (errorMsg.length() > 0) {
                consecutiveErrors++;
                if (consecutiveErrors >= 2) {
                    nextAllowedFetchMs = millis() + CAM_ERROR_BACKOFF_MS;
                }
                lock();
                if (viewActive && currentEpoch == capturedEpoch) display.setCameraStatusText(errorMsg);
                unlock();
            }

            vTaskDelay(pdMS_TO_TICKS(60));
        }
    }

    static void fetchTaskEntry(void* arg) {
        static_cast<CameraManager*>(arg)->fetchWorkerLoop();
    }

public:
    CameraManager(NvsConfigManager& n, DisplayHAL& d, SfxSynth& s)
        : nvs(n), display(d), sfx(s) {}

    void begin() {
        mux = xSemaphoreCreateMutex();
        if (!mux) {
            serialWriteLine("ERR:CAMERA_MUTEX");
            return;
        }
        jpegBuf = static_cast<uint8_t*>(ps_malloc(CAM_MAX_JPEG_BYTES));
        if (!jpegBuf) {
            jpegBuf = static_cast<uint8_t*>(malloc(CAM_MAX_JPEG_BYTES));
        }
        loadProfilesFromNvs();
        if (!jpegBuf || xTaskCreatePinnedToCore(fetchTaskEntry, "CamFetchTask", 8192, this, 1,
                                               &fetchTaskHandle, 1) != pdPASS) {
            free(jpegBuf);
            jpegBuf = nullptr;
            serialWriteLine("ERR:CAMERA_WORKER");
        }
    }

    bool isReady() const { return mux && jpegBuf && fetchTaskHandle; }

    int syncProfiles(JsonArrayConst arr) {
        if (!mux || arr.isNull() || arr.size() > CAM_MAX_PROFILES) return -1;
        std::vector<CameraProfile> updated;
        for (JsonObjectConst o : arr) {
            CameraProfile p;
            p.id = o["id"] | "";
            p.name = o["name"] | p.id;
            p.snapshotUrl = o["snapshot_url"] | "";
            p.mode = o["mode"] | "BRIDGE";
            p.sentinel = o["sentinel"] | false;
            p.id.trim();
            p.name.trim();
            p.snapshotUrl.trim();
            if (p.id.isEmpty() || p.id.length() > 40 || !isAllowedSnapshotUrl(p.snapshotUrl)) return -1;
            for (const auto& existing : updated) if (existing.id == p.id) return -1;
            updated.push_back(p);
        }
        lock();
        const bool saved = publishProfilesLocked(updated);
        const int cnt = profiles.size();
        unlock();
        if (!saved) return -2;

        Serial.printf("EVT:LOG=[Camera] %d perfil(is) sincronizado(s) na Flash NVS.\n", cnt);
        emitCamEvent("SYNC", "Cameras", String(cnt) + " camera(s) sincronizada(s)");
        return cnt;
    }

    static bool isHttpUrl(const String& u) {
        if (u.length() <= 10) return false;
        if (u.indexOf(' ') >= 0 || u.indexOf('\r') >= 0 || u.indexOf('\n') >= 0) return false;
        String low = u;
        low.toLowerCase();
        return low.startsWith("http://") || low.startsWith("https://");
    }

    bool upsertProfile(const String& idIn,
                       const String& nameIn,
                       const String& urlIn,
                       const String& modeIn,
                       bool sentinel,
                       String& errOut) {
        String id = idIn;
        String name = nameIn;
        String url = urlIn;
        String mode = modeIn;
        id.trim();
        name.trim();
        url.trim();
        mode.trim();

        if (id.length() == 0 || id.length() > 40) {
            errOut = "ID da camera invalido.";
            return false;
        }
        if (!isAllowedSnapshotUrl(url)) {
            errOut = "Use um endereco IPv4 privado da LAN para a camera ou bridge.";
            return false;
        }
        if (name.length() == 0) {
            name = id;
        }
        if (name.length() > 40) {
            name = name.substring(0, 40);
        }
        String modeUpper = mode;
        modeUpper.toUpperCase();
        if (modeUpper.length() == 0) {
            modeUpper = "DIRECT";
        }

        if (!mux) {
            errOut = "Configuracao das cameras indisponivel.";
            return false;
        }
        lock();
        auto updated = profiles;
        for (auto& c : updated) {
            if (c.id == id) {
                if (url.length() > 0) {
                    if (!isHttpUrl(url)) {
                        unlock();
                        errOut = "URL HTTP/HTTPS invalida.";
                        return false;
                    }
                    c.snapshotUrl = url;
                }
                c.name = name;
                c.sentinel = sentinel;
                if (mode.length() > 0) {
                    c.mode = modeUpper;
                }
                const bool saved = publishProfilesLocked(updated);
                unlock();
                if (!saved) {
                    errOut = "Falha ao gravar os perfis das cameras.";
                    return false;
                }
                emitCamEvent("UPSERT", name, "Perfil atualizado");
                return true;
            }
        }

        if (!isHttpUrl(url)) {
            unlock();
            errOut = "Informe uma URL http:// ou https:// valida.";
            return false;
        }
        if ((int)profiles.size() >= CAM_MAX_PROFILES) {
            unlock();
            errOut = "Limite de 4 cameras atingido.";
            return false;
        }

        CameraProfile p;
        p.id = id;
        p.name = name;
        p.snapshotUrl = url;
        p.mode = modeUpper;
        p.sentinel = sentinel;
        updated.push_back(p);
        const bool saved = publishProfilesLocked(updated);
        unlock();
        if (!saved) {
            errOut = "Falha ao gravar os perfis das cameras.";
            return false;
        }

        emitCamEvent("UPSERT", name, "Camera adicionada");
        return true;
    }

    bool removeProfile(const String& idIn, String& errOut) {
        String id = idIn;
        id.trim();
        if (id.length() == 0) {
            errOut = "ID da camera obrigatorio.";
            return false;
        }

        String removedName;
        if (!mux) {
            errOut = "Configuracao das cameras indisponivel.";
            return false;
        }

        lock();
        auto updated = profiles;
        for (auto it = updated.begin(); it != updated.end(); ++it) {
            if (it->id == id) {
                removedName = it->name;
                updated.erase(it);
                const bool saved = publishProfilesLocked(updated);
                unlock();
                if (!saved) {
                    errOut = "Falha ao gravar os perfis das cameras.";
                    return false;
                }
                emitCamEvent("REMOVE", removedName, "Camera removida");
                return true;
            }
        }
        unlock();
        errOut = "Camera nao encontrada.";
        return false;
    }

    bool startViewByIdOrName(const String& idOrName,
                             const String& badge = "AO VIVO",
                             const String& caption = "",
                             unsigned long timeoutMs = CAM_VIEW_DEFAULT_TIMEOUT_MS,
                             String* matchedNameOut = nullptr) {
        if (!isReady()) return false;
        String badgeCopy = badge.length() > 0 ? badge : String("AO VIVO");
        CameraProfile cam;
        lock();
        bool found = findProfileLocked(idOrName, cam) && isAllowedSnapshotUrl(cam.snapshotUrl);
        if (found) {
            viewActive = true;
            currentEpoch++;
            activeId = cam.id;
            activeName = cam.name;
            activeUrl = cam.snapshotUrl;
            activeBadge = badgeCopy;
            activeCaption = caption;
            viewUntilMs = millis() + timeoutMs;
            lastFetchMs = 0;
            forceFetchNow = true;
            display.showCameraLoading(cam.name, badgeCopy, caption, timeoutMs, currentEpoch);
        }
        unlock();

        if (!found) {
            return false;
        }
        if (matchedNameOut) *matchedNameOut = cam.name;
        notifyUserActivity();
        emitCamEvent("VIEW", cam.name, String("Exibindo no visor 296x240 (") + badgeCopy + ")");
        return true;
    }

    void stopView(bool emitEvent = true) {
        String prevName;
        bool wasActive = false;
        lock();
        wasActive = viewActive;
        prevName = activeName;
        viewActive = false;
        currentEpoch++;
        activeId = "";
        activeUrl = "";
        display.clearCameraWidget();
        unlock();
        Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
        if (emitEvent && wasActive) {
            emitCamEvent("STOP", prevName.length() > 0 ? prevName : String("Visor"), "Visor da camera fechado.");
        }
    }

    bool handleAlertEvent(const String& id, const String& summary) {
        CameraProfile profile;
        lock();
        const bool allowed = sentinelEnabled && findProfileLocked(id, profile) &&
                             profile.id == id && profile.sentinel &&
                             isAllowedSnapshotUrl(profile.snapshotUrl);
        unlock();
        if (!allowed) return false;

        const String caption = summary.length() > 0 ? summary : String("Movimento detectado");
        if (!startViewByIdOrName(profile.id, "SENTINELA", caption, CAM_ALERT_TIMEOUT_MS)) return false;
        setRobotEmotion(EMO_SURPRISED);
        sfx.play(SFX_ALERT);
        emitCamEvent("SENTINELA", profile.name, caption);
        return true;
    }

    void setSentinelEnabled(bool enabled) {
        lock();
        sentinelEnabled = enabled;
        unlock();
        Serial.printf("EVT:LOG=[Camera] Modo Sentinela %s.\n", enabled ? "ATIVADO" : "DESATIVADO");
        emitCamEvent("SENTINELA", "Sistema", enabled ? "Sentinela ativado" : "Sentinela desativado");
    }

    bool isSentinelEnabled() const {
        lock();
        bool v = sentinelEnabled;
        unlock();
        return v;
    }

    void setPatrolConfig(bool enabled, int intervalSec) {
        int clamped = constrain(intervalSec, 5, 120);
        lock();
        patrolEnabled = enabled;
        patrolIntervalSec = clamped;
        lastPatrolMs = 0;
        unlock();
        Serial.printf("EVT:LOG=[Camera] Ronda automatica %s (%ds).\n",
                      enabled ? "ATIVADA" : "DESATIVADA", clamped);
        emitCamEvent("RONDA", "Sistema",
                     enabled ? (String("Ronda ativa a cada ") + String(clamped) + "s") : String("Ronda desativada"));
    }

    bool isPatrolEnabled() const {
        lock();
        bool v = patrolEnabled;
        unlock();
        return v;
    }

    int getPatrolInterval() const {
        lock();
        int v = patrolIntervalSec;
        unlock();
        return v;
    }

    bool isViewing() const {
        lock();
        bool v = viewActive;
        unlock();
        return v;
    }

    String getActiveCameraId() const {
        lock();
        String id = activeId;
        unlock();
        return id;
    }

    int getProfileCount() const {
        lock();
        int n = (int)profiles.size();
        unlock();
        return n;
    }

    String getStatusJson() const {
        JsonDocument doc;
        doc["ok"] = true;
        lock();
        doc["viewing"] = viewActive;
        doc["active_id"] = activeId;
        doc["active_name"] = activeName;
        doc["active_badge"] = activeBadge;
        doc["sentinel_enabled"] = sentinelEnabled;
        doc["patrol_enabled"] = patrolEnabled;
        doc["patrol_interval_s"] = patrolIntervalSec;
        doc["count"] = (int)profiles.size();
        JsonArray arr = doc["cameras"].to<JsonArray>();
        for (const auto& c : profiles) {
            JsonObject o = arr.add<JsonObject>();
            o["id"] = c.id;
            o["name"] = c.name;
            o["mode"] = c.mode;
            o["sentinel"] = c.sentinel;
            o["has_url"] = c.snapshotUrl.length() > 0;
        }
        unlock();
        String out;
        serializeJson(doc, out);
        return out;
    }

    String listCamerasSummary() const {
        lock();
        if (profiles.empty()) {
            unlock();
            return "Nenhuma camera Wi-Fi sincronizada ainda. Cadastre na Bancada para enviar ao ESP32.";
        }
        String res = String("Tenho ") + String(profiles.size()) + " camera(s): ";
        for (size_t i = 0; i < profiles.size(); ++i) {
            if (i > 0) res += ", ";
            res += profiles[i].name;
        }
        res += ".";
        unlock();
        return res;
    }

    void update() {
        unsigned long now = millis();
        bool needClear = false;
        String patrolTargetId = "";
        unsigned long patrolTimeout = CAM_VIEW_DEFAULT_TIMEOUT_MS;

        lock();
        if (viewActive && !display.isCameraWidgetActive()) {
            viewActive = false;
            currentEpoch++;
            activeId = "";
            activeUrl = "";
            needClear = true;
        }
        if (patrolEnabled && !profiles.empty() && nvs.isWifiConnected()) {
            bool suppressForAlert = viewActive && (activeBadge == "SENTINELA") &&
                                    (viewUntilMs > now);
            unsigned long intervalMs = (unsigned long)max(5, patrolIntervalSec) * 1000UL;
            if (!suppressForAlert && (lastPatrolMs == 0 || (now - lastPatrolMs) >= intervalMs)) {
                lastPatrolMs = now;
                const auto& cam = profiles[patrolIndex % profiles.size()];
                patrolIndex = (patrolIndex + 1) % profiles.size();
                patrolTargetId = cam.id;
                patrolTimeout = intervalMs + 10000UL;
            }
        }
        unlock();

        if (needClear) {
            Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
        }
        if (patrolTargetId.length() > 0) {
            startViewByIdOrName(patrolTargetId, "RONDA", "", patrolTimeout);
        }
    }
};

#endif // CIBORGUE_CAMERA_MANAGER_H
