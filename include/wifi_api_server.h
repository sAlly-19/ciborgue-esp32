#ifndef CIBORGUE_WIFI_API_SERVER_H
#define CIBORGUE_WIFI_API_SERVER_H

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <WiFiUdp.h>
#include <ArduinoJson.h>
#include "config.h"
#include "robot_types.h"
#include "nvs_config.h"
#include "led_controller.h"
#include "display_hal.h"
#include "memory_manager.h"
#include "pomodoro_manager.h"
#include "touch_sensor.h"
#include "tools_controller.h"
#include "gemini_brain.h"
#include "sfx_synth.h"
#include "captive_portal.h"
#include "power_manager.h"
#include "personality_manager.h"
#include "alarm_manager.h"
#include "camera_manager.h"
#include "mesh_manager.h"
#include "voice_manager.h"
#include "ai_job_queue.h"
#include "lan_https_server.h"
#include "dated_reminders.h"

extern LanTlsIdentity lanTlsIdentity;
extern DatedReminders reminders;

extern void processSerialCommand(String cmd);
extern String buildSafeBootStatusJson();
extern void setRobotState(RobotState newState);
extern void setRobotEmotion(FaceEmotion newEmotion);
extern void sendTelemetryPacket();
extern void setDeskClockMode(bool active);
extern bool cancelTimer(uint32_t id);
extern void speakOutLoud(const String& text);

/**
 * Subclasse de WebServer com timeout curto (300 ms) para sockets ociosos e diagnóstico de TLS/parse.
 */
class PortalAwareWebServer : public WebServer {
public:
    std::function<void(const char*)> onBadReq;

    PortalAwareWebServer() : WebServer(CaptivePortalManager::setupAddress(), 80) {}

    void handleClient() override {
        if (_currentStatus == HC_NONE) {
            _currentClient = _server.available();
            if (!_currentClient) {
                if (_nullDelay) {
                    delay(1);
                }
                return;
            }
            _currentStatus = HC_WAIT_READ;
            _statusChange = millis();
        }

        bool keepCurrentClient = false;
        bool callYield = false;

        if (_currentClient.connected()) {
            switch (_currentStatus) {
            case HC_NONE:
                break;
            case HC_WAIT_READ:
                if (_currentClient.available()) {
                    if (_currentClient.peek() == 0x16) {
                        if (onBadReq) onBadReq("TLS_ON_PORT80");
                    } else if (_parseRequest(_currentClient)) {
                        _currentClient.setTimeout(HTTP_MAX_SEND_WAIT / 1000);
                        _contentLength = CONTENT_LENGTH_NOT_SET;
                        _handleRequest();
                    } else {
                        if (onBadReq) onBadReq("PARSE_FAIL");
                    }
                } else {
                    if ((unsigned long)(millis() - _statusChange) <= 300UL) {
                        keepCurrentClient = true;
                    } else {
                        if (onBadReq) onBadReq("IDLE_SOCK_300MS");
                    }
                    callYield = true;
                }
                break;
            case HC_WAIT_CLOSE:
                if ((unsigned long)(millis() - _statusChange) <= HTTP_MAX_CLOSE_WAIT) {
                    keepCurrentClient = true;
                    callYield = true;
                }
                break;
            }
        }

        if (!keepCurrentClient) {
            _currentClient = WiFiClient();
            _currentStatus = HC_NONE;
            _currentUpload.reset();
        }

        if (callYield) {
            yield();
        }
    }
};

class WifiApiServer {
private:
    PortalAwareWebServer server;
    LanHttpsServer api;
    unsigned long lastHttpsAttempt = 0;
    WiFiUDP udp;
    NvsConfigManager& nvs;
    LedController& led;
    DisplayHAL& display;
    MemoryManager& memory;
    PomodoroManager& pomodoro;
    TouchHeadSensor& touchSensor;
    ToolsController& tools;
    GeminiBrain& brain;
    SfxSynth& sfx;
    CaptivePortalManager& portal;
    PowerManager& power;
    PersonalityManager& personality;
    AlarmManager& alarms;
    CameraManager& cameras;
    MeshManager& mesh;
    VoiceManager& voice;
    AiJobQueue& aiQueue;
    volatile RobotState& currentState;
    FaceEmotion& currentEmotion;
    TimerSchedule& timers;
    bool routesRegistered = false;
    bool httpStarted = false;
    bool diagnosticOnly = false;
    bool staServicesStarted = false;
    bool discoveryReady = false;

    struct RateLimitSlot {
        uint32_t ip = 0;
        unsigned long windowStartMs = 0;
        uint16_t count = 0;
    };
    RateLimitSlot rateSlots[8];

    bool checkRateLimit() {
        uint32_t ip = (uint32_t)api.remoteAddress();
        unsigned long now = millis();
        int matchIdx = -1;
        int freeIdx = 0;
        unsigned long oldestMs = now;
        for (int i = 0; i < 8; ++i) {
            if (rateSlots[i].ip == ip && ip != 0) {
                matchIdx = i;
                break;
            }
            if (rateSlots[i].ip == 0) {
                freeIdx = i;
                oldestMs = 0;
            } else if (oldestMs > 0 && rateSlots[i].windowStartMs < oldestMs) {
                oldestMs = rateSlots[i].windowStartMs;
                freeIdx = i;
            }
        }
        int idx = (matchIdx >= 0) ? matchIdx : freeIdx;
        if (rateSlots[idx].ip != ip || (now - rateSlots[idx].windowStartMs) >= 1000UL) {
            rateSlots[idx].ip = ip;
            rateSlots[idx].windowStartMs = now;
            rateSlots[idx].count = 1;
            return true;
        }
        if (rateSlots[idx].count >= HTTP_RATE_LIMIT_RPS) {
            return false;
        }
        rateSlots[idx].count++;
        return true;
    }

    bool rejectRequest(const char* reason) {
        JsonDocument error;
        error["ok"] = false;
        error["error"] = reason;
        String response;
        serializeJson(error, response);
        api.send(400, "application/json", response);
        return false;
    }

    bool readRequestObject(JsonDocument& request) {
        if (deserializeJson(request, api.arg("plain")) || !request.is<JsonObject>()) {
            return rejectRequest("JSON invalido ou corpo diferente de objeto");
        }
        return true;
    }

    bool guardApiRequest() {
        if (!nvs.validateBearerToken(api.authorization())) {
            api.send(401, "application/json", "{\"ok\":false,\"error\":\"Nao autorizado\"}");
            return false;
        }
        if (!checkRateLimit()) {
            api.send(429, "application/json", "{\"ok\":false,\"error\":\"Rate limit excedido\"}");
            return false;
        }
        if (api.arg("plain").length() > HTTP_MAX_BODY_BYTES) {
            api.send(413, "application/json", "{\"ok\":false,\"error\":\"Payload muito grande\"}");
            return false;
        }
        return true;
    }

    template <typename Fn>
    void onApi(const char* uri, HTTPMethod method, Fn fn) {
        api.on(uri, method == HTTP_GET ? LanHttpsServer::Method::Get : LanHttpsServer::Method::Post, [this, fn, uri, method]() {
            if (!guardApiRequest()) return;
            if (diagnosticOnly) {
                if (method == HTTP_GET && strcmp(uri, "/api/status") == 0) {
                    api.send(200, "application/json", buildSafeBootStatusJson());
                } else {
                    api.send(503, "application/json", "{\"ok\":false,\"error\":\"Modo seguro\"}");
                }
                return;
            }
            fn();
        });
    }

    String buildStatusJson() {
        JsonDocument doc;
        doc["ok"]          = true;
        doc["api_revision"] = 3;
        JsonObject capabilities = doc["capabilities"].to<JsonObject>();
        capabilities["display"] = display.isPhysicalDisplayReady();
        capabilities["lip_sync"] = true;
        capabilities["memory_proposals"] = true;
        capabilities["cameras"] = true;
        capabilities["camera_upsert"] = true;
        capabilities["mesh"] = true;
        capabilities["physical_audio"] = ENABLE_PHYSICAL_AUDIO != 0;
        capabilities["voice_listen"] = ENABLE_PHYSICAL_AUDIO != 0;
        if (display.isPhysicalDisplayReady()) writeDisplayState(doc["display"].to<JsonObject>());
        JsonArray emotions = capabilities["emotions"].to<JsonArray>();
        for (int i = EMO_NEUTRAL; i < EMO_COUNT; ++i) {
            emotions.add(emotionToString(static_cast<FaceEmotion>(i)));
        }
        JsonArray sounds = capabilities["sounds"].to<JsonArray>();
        for (int i = SFX_BOOT; i < SFX_COUNT; ++i) {
            sounds.add(sfxKindToString(static_cast<SfxKind>(i)));
        }
        doc["device"]      = "Ciborgue ESP32-S3 (N16R8)";
        doc["hostname"]    = "ciborgue-" + nvs.getDeviceId() + ".local";
        doc["ap_password_change_required"] = nvs.needsApPasswordChange();
        doc["state"]       = stateToString(currentState);
        doc["emotion"]     = emotionToString(currentEmotion);
        doc["last_reply"]  = brain.getLastReply();
        doc["temp_c"]      = serialized(String(temperatureRead(), 1));
        doc["wifi_ok"]     = nvs.isWifiConnected();
        doc["lan_https_ready"] = nvs.isWifiConnected() && api.isStarted();
        nvs.listWifiProfiles(doc["wifi_profiles"].to<JsonArray>());
        doc["wifi_config_status"] = nvs.getWifiConfigResult();
        doc["wifi_ssid"]   = nvs.getWifiSsid();
        doc["wifi_rssi"]   = nvs.isWifiConnected() ? WiFi.RSSI() : 0;
        doc["ip"]          = nvs.isWifiConnected() ? WiFi.localIP().toString() : "0.0.0.0";
        doc["has_key"]     = nvs.hasGeminiKey();
        doc["city"]        = nvs.getDefaultCity();
        doc["heap_kb"]     = ESP.getFreeHeap() / 1024;
        doc["heap_min_kb"] = ESP.getMinFreeHeap() / 1024;
        doc["heap_largest_kb"] = ESP.getMaxAllocHeap() / 1024;
        doc["psram_kb"]    = ESP.getFreePsram() / 1024;
        doc["uptime_s"]    = millis() / 1000;
        doc["led_r"]       = led.getR();
        doc["led_g"]       = led.getG();
        doc["led_b"]       = led.getB();

        const uint32_t timerNow = millis();
        const RobotTimer activeTimer = timers.next(timerNow);
        if (activeTimer.active && !millisDeadlineReached(timerNow, activeTimer.targetMillis)) {
            doc["timer_rem_s"]   = (activeTimer.targetMillis - timerNow) / 1000;
            doc["timer_total_s"] = activeTimer.durationSec;
            doc["timer_label"]   = activeTimer.label;
        } else {
            doc["timer_rem_s"]   = 0;
            doc["timer_total_s"] = 0;
            doc["timer_label"]   = "";
        }

        doc["pomo_active"]  = pomodoro.isActive();
        doc["pomo_phase"]   = (pomodoro.getPhase() == POMO_FOCUS) ? "FOCUS" : ((pomodoro.getPhase() == POMO_BREAK) ? "BREAK" : "INACTIVE");
        doc["pomo_rem_s"]   = pomodoro.getRemainingSec();
        doc["pomo_total_s"] = pomodoro.getTotalPhaseSec();
        doc["pomo_goal"]    = pomodoro.getGoal();

        doc["net_mode"]      = netModeToString(nvs.getNetMode());
        doc["portal_active"] = portal.isActive();
        doc["ap_ip"]         = portal.isActive() ? WiFi.softAPIP().toString() : "";
        doc["ap_clients"]    = portal.isActive() ? WiFi.softAPgetStationNum() : 0;
        doc["power_stage"]   = powerStageToString(power.getStage());
        doc["sfx_vol"]       = nvs.getSfxVolume();
        doc["sfx_mute"]      = nvs.isSfxMuted();
        doc["sfx_physical"] = ENABLE_PHYSICAL_AUDIO != 0;
        doc["sfx_ready"] = sfx.isReady();
        doc["cam_ready"] = cameras.isReady();
        aiQueue.writeDiagnostics(doc["diagnostics"].to<JsonObject>());
        doc["sfx_idle"]      = nvs.isSfxIdleEnabled();
        doc["mic_vad"]       = nvs.isMicVadEnabled();
        doc["wake_thresh"]   = nvs.getWakeThresholdPct();
        doc["mic_rms"]       = voice.getLastMicRms();
        doc["voice_ready"] = voice.isVoiceReady();
        doc["wake_ready"] = voice.isWakeReady();
        doc["mic_listening"] = voice.isListening();
        doc["tts_voice"]     = nvs.getTtsVoice();
        doc["tts_speaking"]  = voice.isSpeaking();
        doc["fast_path"]     = nvs.isFastPathEnabled();
        doc["tft_brightness"] = nvs.getTftBrightness();
        doc["ble_enabled"]   = nvs.isBleEnabled();
        doc["device_id"]     = nvs.getDeviceId();
        doc["device_name"]   = nvs.getDeviceName();
        doc["device_room"]   = nvs.getDeviceRoom();
        doc["mesh_peers"]    = mesh.getPeerCount();
        doc["cam_active"]    = cameras.isViewing();
        doc["cam_id"]        = cameras.getActiveCameraId();
        doc["cam_sentinel"]  = cameras.isSentinelEnabled();
        doc["cam_patrol"]    = cameras.isPatrolEnabled();

        const PetState& ps = personality.getState();
        doc["desk_clock"]    = display.isDeskClockActive();
        doc["alarm_ringing"] = alarms.isRinging();
        doc["alarms_count"]  = alarms.getTotalCount();
        doc["affection"]     = ps.affection;
        doc["energy"]        = ps.energy;
        doc["mood"]          = ps.mood;
        doc["mood_label"]    = personality.getMoodLabel();

        String out;
        serializeJson(doc, out);
        return out;
    }

    void writeDisplayState(JsonObject response) {
        response["rotation"] = display.getRotation();
        response["inverted"] = display.isInverted();
        response["brightness"] = display.getBrightness();
    }

    void sendDisplayState() {
        if (!display.isPhysicalDisplayReady()) {
            api.send(503, "application/json", "{\"ok\":false,\"error\":\"Tela indisponivel\"}");
            return;
        }
        JsonDocument doc;
        JsonObject response = doc.to<JsonObject>();
        response["ok"] = true;
        writeDisplayState(response);
        String out;
        serializeJson(doc, out);
        api.send(200, "application/json", out);
    }

    void setupRoutes() {
        server.onNotFound([this]() {
            if (server.method() == HTTP_OPTIONS) {
                server.send(204);
                return;
            }
            if (portal.isSoftApRequest(server) && !server.uri().startsWith("/api/")) {
                String apIpStr = WiFi.softAPIP().toString();
                if (server.hostHeader().startsWith(apIpStr)) {
                    portal.logDebug("NOT_FOUND host=" + server.hostHeader() + " uri=" + server.uri());
                    portal.serveSetupPage(server);
                } else {
                    server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
                    String target = String("http://") + apIpStr + "/";
                    server.sendHeader("Location", target, true);
                    server.send(302, "text/html",
                                String("<html><body><a href='") + target + "'>Setup</a></body></html>");
                    WiFiClient cli = server.client();
                    portal.finishAndLogClient(cli, ("NOT_FOUND host=" + server.hostHeader() + " uri=" + server.uri()).c_str());
                }
                return;
            }
            server.send(404, "application/json", "{\"ok\":false,\"error\":\"Endpoint nao encontrado\"}");
        });

        onApi("/api/status", HTTP_GET, [this]() {
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/display", HTTP_GET, [this]() {
            sendDisplayState();
        });

        onApi("/api/display", HTTP_POST, [this]() {
            JsonDocument req;
            const auto invalidJson = deserializeJson(req, api.arg("plain"));
            JsonVariantConst rotation = req["rotation"];
            JsonVariantConst brightness = req["brightness"];
            JsonVariantConst inverted = req["inverted"];
            const bool hasRotation = !rotation.isNull();
            const bool hasBrightness = !brightness.isNull();
            const bool hasInverted = !inverted.isNull();
            if (invalidJson || (!hasRotation && !hasBrightness && !hasInverted) ||
                (hasRotation && (!rotation.is<int>() || rotation.as<int>() < 0 || rotation.as<int>() > 3)) ||
                (hasBrightness && !brightness.is<uint8_t>()) ||
                (hasInverted && !inverted.is<bool>())) {
                api.send(400, "application/json", "{\"ok\":false,\"error\":\"Ajuste de tela invalido\"}");
                return;
            }
            if (display.isPhysicalDisplayReady()) {
                power.registerActivity();
                if (hasRotation) display.setRotation(rotation.as<uint8_t>());
                if (hasInverted) display.setInvert(inverted.as<bool>());
                if (hasBrightness) power.setDisplayBrightness(brightness.as<uint8_t>());
            }
            sendDisplayState();
        });

        onApi("/api/chat", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (deserializeJson(req, api.arg("plain"))) {
                api.send(400, "application/json", "{\"ok\":false,\"error\":\"JSON invalido\"}");
                return;
            }
            String message = req["message"] | req["prompt"] | req["text"] | "";
            message.trim();
            if (message.length() == 0) {
                api.send(400, "application/json", "{\"ok\":false,\"error\":\"Campo 'message' vazio\"}");
                return;
            }
            if (message.length() > SERIAL_MAX_CMD_LEN) {
                api.send(413, "application/json", "{\"ok\":false,\"error\":\"Mensagem muito longa\"}");
                return;
            }

            serialPrintf("EVT:LOG=[HTTP API] Pergunta enfileirada: %s\n", message.c_str());
            uint32_t jobId = aiQueue.enqueue(message, "http");
            if (jobId == 0) {
                api.send(503, "application/json", "{\"ok\":false,\"error\":\"Fila de IA ocupada\"}");
                return;
            }

            JsonDocument res;
            res["ok"] = true;
            res["job_id"] = String(jobId);
            res["status"] = "pending";
            String out;
            serializeJson(res, out);
            api.send(202, "application/json", out);
        });

        onApi("/api/chat/result", HTTP_GET, [this]() {
            String idStr = api.arg("id");
            idStr.trim();
            uint32_t jobId = (uint32_t)strtoul(idStr.c_str(), nullptr, 10);
            String out;
            if (jobId == 0 || !aiQueue.buildResultJson(jobId, out)) {
                api.send(404, "application/json", "{\"ok\":false,\"error\":\"Job nao encontrado\"}");
                return;
            }
            api.send(200, "application/json", out);
        });

        onApi("/api/memory_proposal", HTTP_POST, [this]() {
            JsonDocument req;
            const auto invalidJson = deserializeJson(req, api.arg("plain"));
            const String id = req["id"] | "";
            const String action = req["action"] | "";
            if (invalidJson || id.isEmpty() || (action != "keep" && action != "dismiss")) {
                api.send(400, "application/json", "{\"ok\":false,\"error\":\"Proposta invalida\"}");
                return;
            }
            String message;
            const bool resolved = memory.resolveConversationProposal(id, action == "keep", message);
            JsonDocument response;
            response["ok"] = resolved;
            response["resolved"] = resolved;
            response["message"] = message;
            String out;
            serializeJson(response, out);
            api.send(resolved ? 200 : 400, "application/json", out);
        });

        onApi("/api/emotion", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String emo = req["emotion"] | req["emocao"] | "NEUTRAL";
            FaceEmotion parsed = stringToEmotion(emo);
            personality.pinManualEmotion(parsed);
            setRobotEmotion(parsed);
            sendTelemetryPacket();
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/state", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String st = req["state"] | "IDLE";
            st.trim();
            setRobotState(st.equalsIgnoreCase("BOOT") ? STATE_BOOT : stringToState(st));
            sendTelemetryPacket();
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/led", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;

            if (req["color"].is<const char*>() || req["cor"].is<const char*>()) {
                String cor = req["color"] | req["cor"] | "azul";
                String efeito = req["effect"] | req["efeito"] | "solido";
                bool applied = false;
                const String reply = led.setNamedColor(cor, efeito, &applied);
                if (!applied) {
                    rejectRequest(reply.c_str());
                    return;
                }
            } else {
                String modeStr = req["mode"] | "SOLID";
                modeStr.toUpperCase();
                LedEffectMode mode = LED_MODE_SOLID;
                if (modeStr == "PULSE" || modeStr == "PULSAR") mode = LED_MODE_PULSE;
                else if (modeStr == "RAINBOW" || modeStr == "ARCO_IRIS") mode = LED_MODE_RAINBOW;
                else if (modeStr == "ALERT" || modeStr == "ALERTA") mode = LED_MODE_ALERT;
                else if (modeStr != "STATE" && modeStr != "SOLID") {
                    rejectRequest("Efeito do LED desconhecido");
                    return;
                }
                if (modeStr == "STATE") {
                    led.setStateMode();
                } else {
                    if (!req["r"].is<uint8_t>() || !req["g"].is<uint8_t>() || !req["b"].is<uint8_t>()) {
                        rejectRequest("Informe os tres canais RGB entre 0 e 255");
                        return;
                    }
                    led.setCustomColor(req["r"].as<uint8_t>(), req["g"].as<uint8_t>(), req["b"].as<uint8_t>(), mode);
                }
            }
            power.registerActivity();
            sendTelemetryPacket();
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/timers", HTTP_GET, [this]() {
            JsonDocument list;
            timers.writeList(list.to<JsonArray>(), millis());
            String body;
            serializeJson(list, body);
            api.send(200, "application/json", body);
        });

        onApi("/api/reminders", HTTP_GET, [this]() {
            JsonDocument list;
            reminders.writeList(list.to<JsonArray>());
            String body;
            serializeJson(list, body);
            api.send(200, "application/json", body);
        });

        onApi("/api/reminders", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            const String action = req["action"] | "";
            uint32_t id = 0;
            if (action == "add") {
                const int64_t due = req["due_utc"].as<int64_t>();
                String label = req["label"] | "";
                label.trim();
                if (!req["due_utc"].is<int64_t>() || !DatedReminders::validDate(due) ||
                    !DatedReminders::validLabel(label)) {
                    rejectRequest("Informe due_utc em segundos Unix e um label de ate 96 bytes");
                    return;
                }
                id = reminders.add(due, label);
                if (!id) {
                    api.send(503, "application/json", "{\"ok\":false,\"error\":\"Agenda cheia ou falha de persistencia\"}");
                    return;
                }
            } else if (action == "cancel") {
                id = req["id"] | uint32_t(0);
                if (!id) {
                    rejectRequest("Informe o ID do lembrete");
                    return;
                }
                const auto result = reminders.cancel(id);
                if (result != DatedReminders::CancelResult::Removed) {
                    api.send(result == DatedReminders::CancelResult::Missing ? 404 : 503,
                             "application/json", "{\"ok\":false,\"error\":\"Lembrete nao cancelado\"}");
                    return;
                }
            } else {
                rejectRequest("Use add ou cancel para lembretes");
                return;
            }

            JsonDocument response;
            response["ok"] = true;
            response["id"] = id;
            String body;
            serializeJson(response, body);
            api.send(200, "application/json", body);
        });

        onApi("/api/timer", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String action = req["action"] | req["acao"] | "";
            action.trim();
            action.toLowerCase();
            const bool stop = action == "cancelar" || action == "parar" || action == "stop";
            const int seconds = req["seconds"] | req["segundos"] | 0;
            if (!stop && (action != "iniciar" || seconds < 1 || seconds > 86400)) {
                rejectRequest("Informe a acao e a duracao entre 1 e 86400 segundos");
                return;
            }
            const String label = req["label"] | req["lembrete"] | "Tempo esgotado!";
            if (!req["id"].isNull() && (!req["id"].is<uint32_t>() || req["id"].as<uint32_t>() == 0)) {
                rejectRequest("ID de timer invalido");
                return;
            }
            uint32_t id = req["id"] | uint32_t(0);
            String msg;
            if (stop) {
                if (!cancelTimer(id)) {
                    api.send(404, "application/json", "{\"ok\":false,\"error\":\"Timer nao encontrado\"}");
                    return;
                }
                msg = "Timer cancelado.";
            } else {
                msg = tools.toolDefinirTimer(seconds, label, action, &id);
                if (!id) {
                    api.send(503, "application/json", "{\"ok\":false,\"error\":\"Limite de timers atingido\"}");
                    return;
                }
            }
            power.registerActivity();
            sendTelemetryPacket();

            JsonDocument res;
            res["ok"] = true;
            res["message"] = msg;
            res["timer_rem_s"] = stop ? 0 : seconds;
            if (id) res["id"] = id;
            res["timer_label"] = label;
            String out;
            serializeJson(res, out);
            api.send(200, "application/json", out);
        });

        // Endpoint de Tarefas NVS (/api/tasks)
        onApi("/api/tasks", HTTP_GET, [this]() {
            api.send(200, "application/json", memory.getTasksJson());
        });

        onApi("/api/tasks", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String action = req["action"] | "add";
            action.toLowerCase();
            const String title = req["title"] | "";
            const int id = req["id"] | 0;
            if (action == "done" || action == "concluir" || action == "completar" ||
                action == "del" || action == "remover" || action == "excluir") {
                if (id < 1) {
                    rejectRequest("Informe um ID de tarefa valido");
                    return;
                }
            } else if (action != "add" && action != "adicionar" &&
                       action != "criar" && action != "limpar") {
                rejectRequest("Acao de tarefa invalida");
                return;
            }
            bool applied = false;
            const String result = tools.toolGerenciarTarefas(action, title, id, &applied);
            if (!applied) {
                rejectRequest(result.c_str());
                return;
            }
            api.send(200, "application/json", memory.getTasksJson());
        });

        onApi("/api/memories", HTTP_GET, [this]() {
            api.send(200, "application/json", memory.getMemoriesJson());
        });

        onApi("/api/memories", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String action = req["action"] | "adicionar";
            action.toLowerCase();
            const String fact = req["fact"] | req["fato"] | "";
            bool applied = false;
            String result;
            if (action == "remover") {
                result = memory.removeMemoryByFact(fact, &applied);
            } else if (action == "adicionar" || action == "add" || action == "limpar" ||
                       action == "apagar_tudo") {
                result = tools.toolSalvarMemoria(action, fact, &applied);
            } else {
                rejectRequest("Acao de memoria invalida");
                return;
            }
            if (!applied) {
                rejectRequest(result.c_str());
                return;
            }
            api.send(200, "application/json", memory.getMemoriesJson());
        });

        // Endpoint de Pomodoro (/api/pomodoro)
        onApi("/api/pomodoro", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String action = req["action"] | "";
            action.trim();
            action.toLowerCase();
            const bool stop = action == "cancelar" || action == "parar" || action == "stop";
            const int focus = req["focus_min"] | 0;
            const int brk = req["break_min"] | 0;
            if (!stop && (action != "iniciar" || focus < 1 || focus > 180 || brk < 1 || brk > 60)) {
                rejectRequest("Informe a acao, foco de 1 a 180 min e pausa de 1 a 60 min");
                return;
            }
            const String goal = req["goal"] | "Foco";
            power.registerActivity();
            String msg = tools.toolIniciarPomodoro(action, focus, brk, goal);
            JsonDocument res;
            res["ok"] = true;
            res["message"] = msg;
            String out;
            serializeJson(res, out);
            api.send(200, "application/json", out);
        });

        // Endpoint de Carinho (/api/pet)
        onApi("/api/pet", HTTP_POST, [this]() {
            touchSensor.triggerPetReaction(true);
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/config", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;

            if (!req["wifi_ssid"].isUnbound() || !req["wifi_password"].isUnbound()) {
                if (!req["wifi_ssid"].is<const char*>() || !req["wifi_password"].is<const char*>() ||
                    (!req["wifi_replace"].isUnbound() && !req["wifi_replace"].is<const char*>())) {
                    rejectRequest("Informe a rede e a senha Wi-Fi");
                    return;
                }
                const char* error = nvs.stageWifi(req["wifi_ssid"].as<String>(),
                                                  req["wifi_password"].as<String>(),
                                                  req["wifi_replace"] | "");
                if (error) {
                    rejectRequest(error);
                    return;
                }
            }

            if (req["gemini_key"].is<const char*>()) {
                String k = req["gemini_key"].as<String>();
                k.trim();
                if (k.length() > 10) nvs.saveGeminiKey(k);
            }
            if (req["city"].is<const char*>()) {
                String c = req["city"].as<String>();
                c.trim();
                if (c.length() > 0) nvs.saveDefaultCity(c);
            }
            if (req["sfx_vol"].is<int>()) {
                nvs.saveSfxVolume(req["sfx_vol"].as<int>());
            }
            if (req["sfx_mute"].is<bool>()) {
                nvs.saveSfxMuted(req["sfx_mute"].as<bool>());
            }
            if (req["sfx_idle"].is<bool>()) {
                nvs.saveSfxIdleEnabled(req["sfx_idle"].as<bool>());
            }
            if (req["fast_path"].is<bool>()) {
                nvs.saveFastPathEnabled(req["fast_path"].as<bool>());
            }
            if (req["wake_thresh"].is<int>()) {
                nvs.saveWakeThresholdPct(req["wake_thresh"].as<int>());
            }
            if (req["tft_brightness"].is<uint8_t>()) {
                power.setDisplayBrightness(req["tft_brightness"].as<uint8_t>());
            }
            if (req["device_name"].is<const char*>() || req["device_room"].is<const char*>()) {
                String devName = req["device_name"].is<const char*>() ? req["device_name"].as<String>() : nvs.getDeviceName();
                String devRoom = req["device_room"].is<const char*>() ? req["device_room"].as<String>() : nvs.getDeviceRoom();
                devName.trim();
                devRoom.trim();
                if (devName.length() > 0) {
                    nvs.saveIdentity(devName, devRoom.length() > 0 ? devRoom : String("LAN"));
                    mesh.broadcastHello();
                }
            }
            if (req["mesh_key"].is<const char*>()) {
                String mk = req["mesh_key"].as<String>();
                mk.trim();
                nvs.saveMeshKey(mk);
            }
            power.registerActivity();
            sendTelemetryPacket();
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/audio", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (!readRequestObject(req)) return;
            if (req["volume"].is<int>()) {
                nvs.saveSfxVolume(req["volume"].as<int>());
            }
            if (req["mute"].is<bool>()) {
                nvs.saveSfxMuted(req["mute"].as<bool>());
            }
            if (req["idle_chirps"].is<bool>()) {
                nvs.saveSfxIdleEnabled(req["idle_chirps"].as<bool>());
            }
            if (req["wake_thresh"].is<int>()) {
                nvs.saveWakeThresholdPct(req["wake_thresh"].as<int>());
            }
            if (req["mic_vad"].is<bool>()) {
                nvs.saveMicVadEnabled(req["mic_vad"].as<bool>());
            }
            if (req["mic_threshold"].is<int>()) {
                nvs.saveMicVadThreshold(req["mic_threshold"].as<int>());
            }
            if (req["tts_voice"].is<const char*>()) {
                nvs.saveTtsVoice(req["tts_voice"].as<String>());
            }
            if (req["play"].is<const char*>()) {
                sfx.play(stringToSfxKind(req["play"].as<String>()));
            }
            if (req["test_speaker"] | false) {
                voice.runSpeakerDiagnostic();
            }
            if (req["test_mic"] | false) {
                voice.runMicDiagnostic();
            }
            sendTelemetryPacket();
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/sleep", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String mode = req["mode"] | "eco";
            mode.toLowerCase();
            if (mode == "light" || mode == "dormir") {
                api.send(200, "application/json", "{\"ok\":true,\"sleep\":\"LIGHT\"}");
                power.requestLightSleep();
                return;
            } else if (mode == "wake" || mode == "acordar") {
                power.registerActivity();
                sfx.play(SFX_WAKE);
            } else {
                power.enterEcoMode();
            }
            sendTelemetryPacket();
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/portal", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String action = req["action"] | "start";
            action.toLowerCase();
            if (action == "stop") {
                portal.stopPortal();
            } else if (!portal.startPortal(true)) {
                api.send(503, "application/json", "{\"ok\":false,\"error\":\"Portal indisponivel\"}");
                return;
            }
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/alarms", HTTP_GET, [this]() {
            api.send(200, "application/json", alarms.getAlarmsJson());
        });

        onApi("/api/alarms", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String action = req["action"] | "";
            action.trim();
            action.toLowerCase();
            const int id = req["id"] | 0;
            const int hour = req["hour"] | -1;
            const int minute = req["minute"] | -1;
            const int mask = req["daysMask"] | 0x7F;
            if (action == "add") {
                if (hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
                    (!req["daysMask"].isNull() && !req["daysMask"].is<int>()) ||
                    mask < 0 || mask > 0x7F) {
                    rejectRequest("Informe hora e minuto validos");
                    return;
                }
            } else if (action == "del" || action == "remove" || action == "toggle") {
                if (id < 1 || (action == "toggle" && !req["enabled"].is<bool>())) {
                    rejectRequest("Informe o ID e, para toggle, o campo enabled booleano");
                    return;
                }
            } else if (action != "stop" && action != "clear" && action != "list") {
                rejectRequest("Acao de alarme invalida");
                return;
            }
            const String label = req["label"] | "Despertador";
            power.registerActivity();
            String msg;
            bool applied = true;
            if (action == "add") {
                msg = alarms.addAlarm(hour, minute, mask, label, &applied);
            } else if (action == "del" || action == "remove") {
                msg = alarms.removeAlarm(id, &applied);
            } else if (action == "toggle") {
                bool en = req["enabled"] | true;
                msg = alarms.toggleAlarm(id, en, &applied);
            } else if (action == "stop") {
                alarms.stopRinging();
                msg = "Alarme silenciado";
            } else if (action == "clear") {
                msg = alarms.clearAlarms(&applied);
            } else {
                msg = alarms.listAlarmsSummary();
            }
            if (!applied) {
                rejectRequest(msg.c_str());
                return;
            }
            display.setNextAlarmHint(alarms.getNextAlarmHint());
            JsonDocument res;
            res["ok"] = true;
            res["message"] = msg;
            res["alarms_count"] = alarms.getTotalCount();
            String out;
            serializeJson(res, out);
            api.send(200, "application/json", out);
        });

        onApi("/api/personality", HTTP_GET, [this]() {
            if (api.arg("card") == "1") {
                personality.showMoodCard();
            }
            api.send(200, "application/json", personality.getStateJson());
        });

        onApi("/api/personality", HTTP_POST, [this]() {
            power.registerActivity();
            personality.showMoodCard();
            api.send(200, "application/json", personality.getStateJson());
        });

        onApi("/api/desk_clock", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (!readRequestObject(req)) return;
            bool active = req["active"] | true;
            setDeskClockMode(active);
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/command", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (!readRequestObject(req)) return;
            String cmd = req["cmd"] | req["command"] | "";
            cmd.trim();
            if (cmd.length() > 0) {
                processSerialCommand(cmd);
            }
            api.send(200, "application/json", buildStatusJson());
        });

        onApi("/api/clear_history", HTTP_POST, [this]() {
            power.registerActivity();
            brain.clearHistory();
            api.send(200, "application/json", "{\"ok\":true,\"message\":\"Historico limpo\"}");
        });

        onApi("/api/mesh", HTTP_GET, [this]() {
            JsonDocument res;
            res["ok"] = true;
            res["device_id"] = nvs.getDeviceId();
            res["device_name"] = nvs.getDeviceName();
            res["device_room"] = nvs.getDeviceRoom();
            res["peers"] = serialized(mesh.getPeersJson());
            String out;
            serializeJson(res, out);
            api.send(200, "application/json", out);
        });

        onApi("/api/mesh", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            const String target = req["target"] | "*";
            const String action = req["action"] | "";
            if (target.length() && target != "*" && !target.equalsIgnoreCase(nvs.getDeviceId()) &&
                !target.equalsIgnoreCase(nvs.getDeviceName()) && !action.equalsIgnoreCase("discover")) {
                String id = req["msg_id"] | "";
                id.trim();
                if (id.length() > 64) {
                    rejectRequest("ID da operacao invalido");
                    return;
                }
                req["msg_id"] = id.length() ? id : mesh.newOperationId();
            }
            power.registerActivity();
            bool ok = true;
            String msg = mesh.handleApiAction(req.as<JsonObjectConst>(), ok);
            JsonDocument res;
            res["ok"] = ok;
            res["message"] = msg;
            const String id = req["msg_id"] | "";
            if (const char* status = mesh.deliveryStatus(id)) {
                res["operation_id"] = id;
                res["status"] = status;
            }
            res["peers"] = serialized(mesh.getPeersJson());
            String out;
            serializeJson(res, out);
            api.send(200, "application/json", out);
        });

        onApi("/api/mesh/result", HTTP_GET, [this]() {
            const String id = api.arg("id");
            const char* status = mesh.deliveryStatus(id);
            if (!status) {
                api.send(404, "application/json", "{\"ok\":false,\"error\":\"Operacao desconhecida ou expirada\"}");
                return;
            }
            JsonDocument result;
            result["ok"] = true;
            result["operation_id"] = id;
            result["status"] = status;
            String body;
            serializeJson(result, body);
            api.send(200, "application/json", body);
        });

        onApi("/api/pc/result", HTTP_GET, [this]() {
            const String value = api.arg("id");
            char* end = nullptr;
            const uint32_t id = strtoul(value.c_str(), &end, 10);
            if (!id || !end || *end || !tools.hasPcOperation(id)) {
                api.send(404, "application/json", "{\"ok\":false,\"error\":\"Operacao desconhecida ou expirada\"}");
                return;
            }
            JsonDocument result;
            result["ok"] = true;
            result["operation_id"] = id;
            result["status"] = "unknown";
            String body;
            serializeJson(result, body);
            api.send(200, "application/json", body);
        });

        onApi("/api/cameras", HTTP_GET, [this]() {
            api.send(200, "application/json", cameras.getStatusJson());
        });

        onApi("/api/cameras", HTTP_POST, [this]() {
            power.registerActivity();
            JsonDocument req;
            if (deserializeJson(req, api.arg("plain"))) {
                api.send(400, "application/json", "{\"ok\":false,\"error\":\"JSON invalido\"}");
                return;
            }
            String action = req["action"] | "";
            action.toLowerCase();
            action.trim();

            if (action == "sync") {
                const int count = cameras.syncProfiles(req["cameras"].as<JsonArrayConst>());
                if (count == -1) {
                    rejectRequest("Informe uma lista de perfis de camera validos");
                    return;
                }
                if (count == -2) {
                    api.send(503, "application/json", "{\"ok\":false,\"error\":\"Falha ao gravar perfis\"}");
                    return;
                }
            } else if (action == "upsert") {
                String id = req["id"] | "";
                String name = req["name"] | "";
                String snapUrl = req["snapshot_url"] | "";
                String mode = req["mode"] | "DIRECT";
                bool sentinel = req["sentinel"] | false;
                String err;
                if (!cameras.upsertProfile(id, name, snapUrl, mode, sentinel, err)) {
                    JsonDocument res;
                    res["ok"] = false;
                    res["error"] = err;
                    String out;
                    serializeJson(res, out);
                    api.send(400, "application/json", out);
                    return;
                }
            } else if (action == "remove") {
                String id = req["id"] | "";
                String err;
                if (!cameras.removeProfile(id, err)) {
                    JsonDocument res;
                    res["ok"] = false;
                    res["error"] = err;
                    String out;
                    serializeJson(res, out);
                    api.send(400, "application/json", out);
                    return;
                }
            } else if (action == "view") {
                String target = req["id"].is<const char*>() ? req["id"].as<String>() : (req["name"] | "");
                cameras.startViewByIdOrName(target, "AO VIVO", "", CAM_VIEW_DEFAULT_TIMEOUT_MS);
            } else if (action == "stop") {
                cameras.stopView(true);
            } else if (action == "sentinel") {
                bool en = req["enabled"] | false;
                cameras.setSentinelEnabled(en);
            } else if (action == "patrol") {
                bool en = req["enabled"] | false;
                int intervalS = req["interval_s"] | 10;
                cameras.setPatrolConfig(en, intervalS);
            }
            sendTelemetryPacket();
            api.send(200, "application/json", cameras.getStatusJson());
        });

        onApi("/api/cameras/event", HTTP_POST, [this]() {
            JsonDocument req;
            if (!readRequestObject(req)) return;
            const String camId = req["id"] | "";
            const String summary = req["summary"] | "";
            if (camId.isEmpty() || !cameras.handleAlertEvent(camId, summary)) {
                api.send(403, "application/json",
                         "{\"ok\":false,\"error\":\"Sentinela indisponivel para a camera\"}");
                return;
            }
            sendTelemetryPacket();
            api.send(200, "application/json", "{\"ok\":true}");
        });
    }

public:
    WifiApiServer(NvsConfigManager& n, LedController& l, DisplayHAL& d, MemoryManager& mem,
                  PomodoroManager& pomo, TouchHeadSensor& touch, ToolsController& t,
                  GeminiBrain& b, SfxSynth& s, CaptivePortalManager& cp, PowerManager& pw,
                  PersonalityManager& pm, AlarmManager& am, CameraManager& cam, MeshManager& msh,
                  VoiceManager& vc, AiJobQueue& aq, volatile RobotState& st, FaceEmotion& emo, TimerSchedule& tmr)
        : nvs(n), led(l), display(d), memory(mem), pomodoro(pomo),
          touchSensor(touch), tools(t), brain(b), sfx(s), portal(cp), power(pw),
          personality(pm), alarms(am), cameras(cam), mesh(msh), voice(vc), aiQueue(aq),
          currentState(st), currentEmotion(emo), timers(tmr) {}

    void enableDiagnosticOnly() { diagnosticOnly = true; }

    void ensureRoutesRegistered() {
        if (!routesRegistered) {
            static const char* hdrs[] = {"User-Agent", "Authorization"};
            server.collectHeaders(hdrs, 2);
            server.onBadReq = [this](const char* reason) {
                if (portal.isActive()) {
                    portal.logDebug(String("SOCK_") + reason);
                }
            };
            setupRoutes();
            portal.registerRoutes(server);
            routesRegistered = true;
        }
    }

    void ensureHttpStarted() {
        if (!portal.isActive()) return;
        ensureRoutesRegistered();
        server.enableDelay(false);
        server.begin();
        httpStarted = true;
        Serial.println("EVT:LOG=Servidor Web HTTP (Porta 80) ativo e vinculado!");
    }

    void ensureStaServicesStarted() {
        if (staServicesStarted || !nvs.isWifiConnected()) return;
        ensureRoutesRegistered();
        const String hostname = "ciborgue-" + nvs.getDeviceId();
        MDNS.begin(hostname.c_str());
        discoveryReady = udp.begin(4210);
        staServicesStarted = true;
        serialWriteLine(discoveryReady ? "EVT:LOG=Descoberta LAN iniciada." :
                                         "EVT:LOG=Descoberta UDP indisponivel.");
    }

    void beginIfWifiConnected() {
        if (!nvs.isWifiConnected()) return;
        ensureStaServicesStarted();
    }

    void handleClient() {
        if (nvs.isWifiConnected() && !staServicesStarted) {
            ensureStaServicesStarted();
        }
        if (httpStarted && portal.isActive()) {
            server.handleClient();
        }
        api.poll();
        if (!nvs.isWifiConnected() || !staServicesStarted) {
            api.setStationAddress(IPAddress(0, 0, 0, 0));
            return;
        }
        const auto stationAddress = WiFi.localIP();
        api.setStationAddress(stationAddress);
        const auto now = millis();
        if (!api.isStarted() && (lastHttpsAttempt == 0 || now - lastHttpsAttempt >= 5000UL)) {
            lastHttpsAttempt = now;
            if (!api.begin(lanTlsIdentity, stationAddress, nvs.getDeviceToken())) {
                serialWriteLine("EVT:LOG=API HTTPS indisponivel.");
            } else {
                MDNS.addService("https", "tcp", 443);
            }
        }

        int packetSize = discoveryReady ? udp.parsePacket() : 0;
        if (packetSize > 0) {
            char buf[128];
            int len = udp.read(buf, sizeof(buf) - 1);
            if (len > 0) {
                buf[len] = '\0';
                String msg(buf);
                msg.trim();
                if (api.isStarted() && msg.startsWith("CIBORGUE_DISCOVER")) {
                    String resp = String("{\"device\":\"Ciborgue ESP32-S3\",\"ip\":\"") +
                                  WiFi.localIP().toString() + "\",\"port\":443,\"scheme\":\"https\",\"hostname\":\"ciborgue-" +
                                  nvs.getDeviceId() + ".local\"}";
                    udp.beginPacket(udp.remoteIP(), udp.remotePort());
                    udp.print(resp);
                    udp.endPacket();
                }
            }
        }
    }
};

#endif // CIBORGUE_WIFI_API_SERVER_H
