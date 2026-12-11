#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <mbedtls/platform.h>
#include "config.h"
#include "serial_io.h"
#include "robot_types.h"
#include "nvs_config.h"
#include "led_controller.h"
#include "display_hal.h"
#include "audio_hal.h"
#include "sfx_synth.h"
#include "memory_manager.h"
#include "personality_manager.h"
#include "alarm_manager.h"
#include "pomodoro_manager.h"
#include "touch_sensor.h"
#include "captive_portal.h"
#include "power_manager.h"
#include "ble_settings.h"
#include "camera_manager.h"
#include "mesh_manager.h"
#include "tools_controller.h"
#include "offline_engine.h"
#include "gemini_brain.h"
#include "voice_manager.h"
#include "lan_tls_identity.h"
#include "ai_job_queue.h"
#include "wifi_api_server.h"

// Instâncias globais dos subsistemas do Ciborgue
NvsConfigManager nvsConfig;
LanTlsIdentity lanTlsIdentity;
LedController    ledController;
DisplayHAL       displayHal;
AudioHAL         audioHal;
SfxSynth         sfxSynth(audioHal, nvsConfig);
MemoryManager    memoryManager;

volatile RobotState currentState   = STATE_BOOT;
FaceEmotion         currentEmotion = EMO_NEUTRAL;
TimerSchedule       timers;
DatedReminders      reminders;

volatile bool       animPaused     = false;
volatile bool       animIsParked   = false;

PersonalityManager   personalityManager(displayHal, sfxSynth, currentState, currentEmotion);
AlarmManager         alarmManager(ledController, displayHal, sfxSynth, currentState, currentEmotion);
PomodoroManager      pomodoroManager(ledController, displayHal, sfxSynth, personalityManager, currentState, currentEmotion);
TouchHeadSensor      touchSensor(ledController, displayHal, sfxSynth, personalityManager, currentState, currentEmotion);
CaptivePortalManager captivePortal(nvsConfig, displayHal, sfxSynth);
PowerManager         powerManager(nvsConfig, ledController, displayHal, sfxSynth, touchSensor, pomodoroManager, captivePortal, personalityManager, alarmManager);
CameraManager        cameraManager(nvsConfig, displayHal, sfxSynth);
MeshManager          meshManager(nvsConfig, ledController, displayHal, pomodoroManager, alarmManager, sfxSynth, currentState, currentEmotion);
ToolsController      toolsController(ledController, displayHal, nvsConfig, memoryManager, pomodoroManager, sfxSynth, powerManager, captivePortal, personalityManager, alarmManager, cameraManager, meshManager, currentEmotion, timers);
OfflineCommandEngine offlineEngine(nvsConfig, memoryManager, pomodoroManager, sfxSynth, powerManager, captivePortal, toolsController);
GeminiBrain          geminiBrain(nvsConfig, memoryManager, toolsController, offlineEngine, sfxSynth, personalityManager);
VoiceManager         voiceManager(audioHal, nvsConfig, displayHal, sfxSynth, geminiBrain, toolsController, memoryManager, personalityManager, currentState, currentEmotion);
AiJobQueue           aiJobQueue(geminiBrain, displayHal, ledController, memoryManager, captivePortal, currentState, currentEmotion);
WifiApiServer        wifiApiServer(nvsConfig, ledController, displayHal, memoryManager, pomodoroManager, touchSensor, toolsController, geminiBrain, sfxSynth, captivePortal, powerManager, personalityManager, alarmManager, cameraManager, meshManager, voiceManager, aiJobQueue, currentState, currentEmotion, timers);

void speakOutLoud(const String& text) {
    String clean = text;
    clean.replace("\n", " ");
    clean.trim();
    if (clean.length() == 0) return;
    if (clean.length() > CMD_SAY_MAX_LEN) clean = clean.substring(0, CMD_SAY_MAX_LEN);
    serialPrintf("EVT:SAY=%s\n", clean.c_str());
    voiceManager.enqueueSpeak(clean);
}

// Buffer Serial assíncrono não-bloqueante (4 KB, limite de comando 2 KB)
static char serialBuffer[SERIAL_RX_BUF_SIZE];
static size_t serialPos = 0;
static bool serialLineOverflow = false;
static unsigned long lastTelemetryMillis = 0;
static unsigned long alertStartMillis = 0;
static unsigned long lastTimerSyncMillis = 0;
static bool bootStabilityCleared = false;
static bool safeBootActive = false;

static constexpr uint32_t RTC_BOOT_MAGIC = 0xC1B09E01UL;
RTC_DATA_ATTR uint32_t rtcBootMagic = 0;
RTC_DATA_ATTR uint8_t  rtcAbnormalResetCount = 0;
RTC_DATA_ATTR bool rtcSafeBootLatched = false;

BleSettings bleSettings(nvsConfig, powerManager);

static const char* resetReasonToString(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_POWERON:   return "POWERON";
        case ESP_RST_EXT:       return "EXT";
        case ESP_RST_SW:        return "SW";
        case ESP_RST_PANIC:     return "PANIC";
        case ESP_RST_INT_WDT:   return "INT_WDT";
        case ESP_RST_TASK_WDT:  return "TASK_WDT";
        case ESP_RST_WDT:       return "WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "UNKNOWN";
    }
}

static bool isAbnormalResetReason(esp_reset_reason_t reason) {
    return reason == ESP_RST_PANIC ||
           reason == ESP_RST_INT_WDT ||
           reason == ESP_RST_TASK_WDT ||
           reason == ESP_RST_WDT ||
           reason == ESP_RST_BROWNOUT;
}

void onPortalStateChanged(bool active) {
    bleSettings.setPortalSuspended(active);
}

void notifyUserActivity() {
    powerManager.registerActivity();
}

bool isRobotSleeping() {
    return powerManager.isSleepingOrPending();
}

bool hasExplicitEmotionActive() {
    return personalityManager.hasActiveExplicitEmotion();
}

void scheduleSleepyPetRestore(unsigned long holdMs) {
    powerManager.scheduleSleepyFaceRestore(holdMs);
}

void ensureHttpServerReady() {
    wifiApiServer.ensureHttpStarted();
}

void sendTelemetryPacket();
void setRobotState(RobotState newState);
void setRobotEmotion(FaceEmotion newEmotion);

void setDeskClockMode(bool active) {
    displayHal.setDeskClock(active);
    if (active) {
        displayHal.setNextAlarmHint(alarmManager.getNextAlarmHint());
        Serial.println("EVT:DESK_CLOCK=1");
        Serial.println("EVT:WIDGET={\"type\":\"DESK_CLOCK\"}");
    } else {
        Serial.println("EVT:DESK_CLOCK=0");
        Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
    }
    sendTelemetryPacket();
}

bool cancelTimer(uint32_t id) {
    const uint32_t now = millis();
    if (!timers.cancel(now, id)) return false;
    const RobotTimer next = timers.next(now);
    if (next.active) {
        const unsigned remaining = millisDeadlineReached(now, next.targetMillis) ? 0 :
                                   (next.targetMillis - now) / 1000U;
        displayHal.syncTimer(true, remaining, next.durationSec, next.label);
        serialPrintf("EVT:TIMER=%u,%s\n", remaining, next.label.c_str());
    } else {
        displayHal.syncTimer(false, 0, 60, "");
        displayHal.dismissOverlay();
        serialWriteLine("EVT:TIMER=0,");
        serialWriteLine("EVT:WIDGET={\"type\":\"NONE\"}");
    }
    sendTelemetryPacket();
    return true;
}

void cancelActiveTimer() {
    cancelTimer(0);
}

bool handlePriorityTapAction() {
    if (alarmManager.isRinging()) {
        alarmManager.stopRinging();
        return true;
    }
    if (currentState == STATE_ALERT) {
        alertStartMillis = 0;
        setRobotState(captivePortal.isActive() ? STATE_PORTAL : STATE_IDLE);
        setRobotEmotion(EMO_NEUTRAL);
        displayHal.dismissOverlay();
        Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
        return true;
    }
    if (displayHal.isDeskClockActive()) {
        setDeskClockMode(false);
        return true;
    }
    if (cameraManager.isViewing()) {
        cameraManager.stopView(true);
        return true;
    }
    if (displayHal.hasActiveCard()) {
        displayHal.dismissOverlay();
        Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
        return true;
    }
    return false;
}

void setRobotState(RobotState newState) {
    currentState = newState;
    displayHal.setState(newState);
    serialPrintf("EVT:STATE=%s\n", stateToString(newState));
}

void setRobotEmotion(FaceEmotion newEmotion) {
    const bool changed = newEmotion != currentEmotion;
    personalityManager.trackReaction(newEmotion, powerManager.getStage() == PWR_AWAKE);
    currentEmotion = newEmotion;
    displayHal.setEmotion(newEmotion);
    serialPrintf("EVT:EMOTION=%s\n", emotionToString(newEmotion));
    if (!changed) return;
    switch (newEmotion) {
        case EMO_WHISTLING:    sfxSynth.play(SFX_WHISTLE); break;
        case EMO_BLOWING:      sfxSynth.play(SFX_BLOW); break;
        case EMO_RELIEVED:     sfxSynth.play(SFX_SIGH); break;
        case EMO_LAUGHING_HARD: sfxSynth.play(SFX_LAUGH); break;
        default: break;
    }
}

void sendTelemetryPacket() {
    JsonDocument doc;
    doc["state"]      = stateToString(currentState);
    doc["emotion"]    = emotionToString(currentEmotion);
    doc["temp_c"]     = serialized(String(temperatureRead(), 1));
    doc["wifi_ok"]    = nvsConfig.isWifiConnected();
    doc["wifi_ssid"]  = nvsConfig.getWifiSsid();
    doc["wifi_rssi"]  = nvsConfig.isWifiConnected() ? WiFi.RSSI() : 0;
    doc["ip"]         = nvsConfig.isWifiConnected() ? WiFi.localIP().toString() : "0.0.0.0";
    doc["has_key"]    = nvsConfig.hasGeminiKey();
    doc["heap_kb"]    = ESP.getFreeHeap() / 1024;
    doc["heap_min_kb"] = ESP.getMinFreeHeap() / 1024;
    doc["heap_largest_kb"] = ESP.getMaxAllocHeap() / 1024;
    doc["psram_kb"]   = ESP.getFreePsram() / 1024;
    doc["uptime_s"]   = millis() / 1000;
    doc["led_r"]      = ledController.getR();
    doc["led_g"]      = ledController.getG();
    doc["led_b"]      = ledController.getB();

    const uint32_t timerNow = millis();
    const RobotTimer activeTimer = timers.next(timerNow);
    if (activeTimer.active && !millisDeadlineReached(timerNow, activeTimer.targetMillis)) {
        doc["timer_rem_s"]   = (activeTimer.targetMillis - timerNow) / 1000;
        doc["timer_total_s"] = activeTimer.durationSec;
        doc["timer_label"]   = activeTimer.label;
    } else {
        doc["timer_rem_s"]   = 0;
        doc["timer_total_s"] = 0;
    }

    doc["pomo_active"]   = pomodoroManager.isActive();
    doc["pomo_phase"]    = (pomodoroManager.getPhase() == POMO_FOCUS) ? "FOCUS" : ((pomodoroManager.getPhase() == POMO_BREAK) ? "BREAK" : "INACTIVE");
    doc["pomo_rem_s"]    = pomodoroManager.getRemainingSec();
    doc["pomo_total_s"]  = pomodoroManager.getTotalPhaseSec();
    doc["pomo_goal"]     = pomodoroManager.getGoal();

    doc["net_mode"]      = netModeToString(nvsConfig.getNetMode());
    doc["portal_active"] = captivePortal.isActive();
    doc["ap_password_change_required"] = nvsConfig.needsApPasswordChange();
    doc["ap_ip"]         = captivePortal.isActive() ? WiFi.softAPIP().toString() : "";
    doc["ap_clients"]    = captivePortal.isActive() ? WiFi.softAPgetStationNum() : 0;
    doc["power_stage"]   = powerStageToString(powerManager.getStage());
    doc["sfx_vol"]       = nvsConfig.getSfxVolume();
    doc["sfx_mute"]      = nvsConfig.isSfxMuted();
    doc["sfx_physical"] = ENABLE_PHYSICAL_AUDIO != 0;
    doc["sfx_ready"] = sfxSynth.isReady();
    doc["sfx_idle"]      = nvsConfig.isSfxIdleEnabled();
    doc["mic_vad"]       = nvsConfig.isMicVadEnabled();
    doc["wake_thresh"]   = nvsConfig.getWakeThresholdPct();
    doc["mic_rms"]       = voiceManager.getLastMicRms();
    doc["voice_ready"] = voiceManager.isVoiceReady();
    doc["wake_ready"] = voiceManager.isWakeReady();
    doc["mic_listening"] = voiceManager.isListening();
    doc["tts_voice"]     = nvsConfig.getTtsVoice();
    doc["tts_speaking"]  = voiceManager.isSpeaking();
    doc["fast_path"]     = nvsConfig.isFastPathEnabled();
    doc["tft_brightness"] = nvsConfig.getTftBrightness();
    doc["ble_enabled"] = nvsConfig.isBleEnabled();
    doc["ble_connected"] = bleSettings.isConnected();
    doc["ble_ready"] = bleSettings.isReady();
    doc["device_id"]     = nvsConfig.getDeviceId();
    doc["device_name"]   = nvsConfig.getDeviceName();
    doc["device_room"]   = nvsConfig.getDeviceRoom();
    doc["mesh_peers"]    = meshManager.getPeerCount();
    doc["cam_active"]    = cameraManager.isViewing();
    doc["cam_ready"] = cameraManager.isReady();
    doc["cam_id"]        = cameraManager.getActiveCameraId();
    doc["cam_sentinel"]  = cameraManager.isSentinelEnabled();
    doc["cam_patrol"]    = cameraManager.isPatrolEnabled();
    aiJobQueue.writeDiagnostics(doc["diagnostics"].to<JsonObject>());

    doc["desk_clock"]    = displayHal.isDeskClockActive();
    doc["alarm_ringing"] = alarmManager.isRinging();
    doc["alarms_count"]  = alarmManager.getTotalCount();
    const PetState& pet  = personalityManager.getState();
    doc["affection"]     = pet.affection;
    doc["energy"]        = pet.energy;
    doc["mood"]          = pet.mood;
    doc["mood_label"]    = personalityManager.getMoodLabel();

    String out;
    serializeJson(doc, out);
    serialWriteLine("EVT:TELEMETRY=" + out);
}

// Task FreeRTOS dedicada à animação com intervalo alvo de 16 ms
void animTask(void* pvParameters) {
    while (true) {
        if (animPaused) {
            animIsParked = true;
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        animIsParked = false;
        const TickType_t frameStart = xTaskGetTickCount();
        ledController.update(alarmManager.isRinging() ? STATE_ALERT : currentState);
        displayHal.update();
        const TickType_t frameTicks = pdMS_TO_TICKS((currentState == STATE_SPEAK) ? 33 : 16);
        const TickType_t minYieldTicks = pdMS_TO_TICKS((currentState == STATE_SPEAK) ? 10 : 5);
        const TickType_t elapsed = xTaskGetTickCount() - frameStart;
        const TickType_t waitTicks = (elapsed + minYieldTicks < frameTicks) ? (frameTicks - elapsed) : minYieldTicks;
        vTaskDelay(waitTicks);
    }
}

void processSerialCommand(String cmd) {
    cmd.trim();
    if (cmd.length() == 0) return;

    // 1. Ping / Healthcheck + Sincronia Completa (não reseta timer de sono)
    if (cmd == "PING") {
        Serial.println("PONG");
        Serial.println("EVT:PONG");
        sendTelemetryPacket();
        memoryManager.emitAllSyncPackets();
        pomodoroManager.emitStatusPacket(false);
        alarmManager.emitAlarmsPacket();
        personalityManager.emitPersonalityPacket();
        meshManager.emitPeersPacket();
        return;
    }

    if (cmd == "CMD:GET_STATUS" || cmd == "GET:STATUS") {
        sendTelemetryPacket();
        memoryManager.emitAllSyncPackets();
        pomodoroManager.emitStatusPacket(false);
        alarmManager.emitAlarmsPacket();
        personalityManager.emitPersonalityPacket();
        meshManager.emitPeersPacket();
        return;
    }

    // Comandos de Sono explícitos antes de registrar atividade
    if (cmd == "CMD:SLEEP") {
        powerManager.requestLightSleep();
        return;
    }
    if (cmd == "CMD:ECO") {
        powerManager.enterEcoMode();
        return;
    }
    if (cmd == "CMD:WAKE") {
        powerManager.registerActivity();
        sfxSynth.play(SFX_WAKE);
        return;
    }
    if (cmd == "CMD:PET") {
        touchSensor.triggerPetReaction(true);
        return;
    }

    constexpr char lipSyncPrefix[] = "CMD:LIPSYNC=";
    if (cmd.startsWith(lipSyncPrefix)) {
        const char* payload = cmd.c_str() + sizeof(lipSyncPrefix) - 1;
        char* separator;
        const float amp = strtof(payload, &separator);
        if (separator != payload && *separator == ',') {
            char* end;
            const float zcr = strtof(separator + 1, &end);
            if (end != separator + 1 && *end == '\0' &&
                amp >= 0.0f && amp <= 1.0f && zcr >= 0.0f && zcr <= 1.0f) {
                displayHal.setLipSync(amp, zcr);
            }
        }
        return;
    }

    powerManager.registerActivity();

    // Calibração rápida da tela física via Serial (orientação, inversão de cores e brilho)
    if (cmd.startsWith("CMD:TFT_ROT=")) {
        uint8_t rot = (uint8_t)(cmd.substring(12).toInt() & 3);
        displayHal.setRotation(rot);
        Serial.printf("EVT:LOG=Display rotacao=%u\n", (unsigned)rot);
        return;
    }
    if (cmd.startsWith("CMD:TFT_INV=")) {
        bool inv = cmd.substring(12).toInt() != 0;
        displayHal.setInvert(inv);
        Serial.printf("EVT:LOG=Display invert=%d\n", inv ? 1 : 0);
        return;
    }
    if (cmd == "CMD:BLE_PIN") {
        if (nvsConfig.isBleEnabled() && bleSettings.getPin() != 0) Serial.printf("EVT:BLE_PIN=%06lu\n", (unsigned long)bleSettings.getPin());
        else Serial.println("ERR:BLE_DISABLED");
        return;
    }
    if (cmd == "CMD:BLE=0" || cmd == "CMD:BLE=1") {
        const bool enabled = cmd.endsWith("1");
        bleSettings.setEnabled(enabled);
        Serial.printf("EVT:BLE_ENABLED=%d\n", enabled);
        return;
    }
    if (cmd == "CMD:TFT_BRI?") {
        Serial.printf("EVT:TFT_BRI=%u\n", (unsigned)nvsConfig.getTftBrightness());
        return;
    }
    if (cmd.startsWith("CMD:TFT_BRI=")) {
        const char* value = cmd.c_str() + 12;
        char* end;
        const long parsed = strtol(value, &end, 10);
        if (end == value || *end != '\0' || parsed < 0 || parsed > 255) {
            Serial.println("ERR:TFT_BRI_RANGE");
            return;
        }
        const uint8_t bri = parsed;
        powerManager.setDisplayBrightness(bri);
        Serial.printf("EVT:LOG=Display brilho=%u\n", (unsigned)bri);
        sendTelemetryPacket();
        return;
    }
    if (cmd == "CMD:TFT_TEST") {
        displayHal.runColorTest();
        Serial.println("EVT:LOG=Display teste RGB direto concluido");
        return;
    }
    // 2. Portal Cativo Wi-Fi
    if (cmd == "CMD:PORTAL") {
        captivePortal.startPortal(true);
        return;
    }
    if (cmd == "CMD:PORTAL_STOP") {
        captivePortal.stopPortal();
        return;
    }
    if (cmd == "CMD:AP_DEBUG") {
        captivePortal.dumpDebugLog();
        return;
    }

    // 3. Controle de Efeitos Sonoros Nativos, Volume, Mudo e Fast-Path
    if (cmd.startsWith("CMD:SFX=")) {
        sfxSynth.play(stringToSfxKind(cmd.substring(8)));
        return;
    }
    if (cmd.startsWith("CMD:VOL=")) {
        int vol = cmd.substring(8).toInt();
        nvsConfig.saveSfxVolume(vol);
        nvsConfig.saveSfxMuted(vol <= 0);
        if (vol > 0) sfxSynth.play(SFX_WAKE);
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:MUTE=")) {
        bool muted = cmd.substring(9).toInt() != 0;
        nvsConfig.saveSfxMuted(muted);
        if (!muted) sfxSynth.play(SFX_WINK);
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:IDLE_SFX=")) {
        bool on = cmd.substring(13).toInt() != 0;
        nvsConfig.saveSfxIdleEnabled(on);
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:FASTPATH=")) {
        bool on = cmd.substring(13).toInt() != 0;
        nvsConfig.saveFastPathEnabled(on);
        sendTelemetryPacket();
        return;
    }

    // 4. Provisionamento NVS (Wi-Fi, Gemini API Key, Cidade)
    if (cmd.startsWith("CFG:WIFI=")) {
        String payload = cmd.substring(9);
        int sep = payload.indexOf('|');
        if (sep == -1) sep = payload.indexOf(',');
        if (sep != -1) {
            String ssid = payload.substring(0, sep);
            String pass = payload.substring(sep + 1);
            const char* error = nvsConfig.stageWifi(ssid, pass);
            serialPrintf("EVT:WIFI_CONFIG=%s\n", error ? error : "pending");
            sendTelemetryPacket();
        }
        return;
    }

    if (cmd.startsWith("CFG:KEY=")) {
        String key = cmd.substring(8);
        nvsConfig.saveGeminiKey(key);
        geminiBrain.resetCircuit();
        Serial.println("EVT:LOG=Chave Gemini API salva na Flash NVS com sucesso!");
        sendTelemetryPacket();
        return;
    }

    if (cmd.startsWith("CFG:CITY=")) {
        String city = cmd.substring(9);
        nvsConfig.saveDefaultCity(city);
        Serial.printf("EVT:LOG=Cidade padrão salva na NVS: %s\n", city.c_str());
        return;
    }

    // 5. Entrada de Voz / Texto do Usuário para o Cérebro (Assíncrona via AiWorkerTask — nunca bloqueia loop)
    if (cmd.startsWith("MIC:")) {
        String pergunta = cmd.substring(4);
        pergunta.trim();
        if (pergunta.length() == 0) return;

        uint32_t jobId = aiJobQueue.enqueue(pergunta, "serial");
        if (jobId == 0) {
            serialWriteLine("ERR:AI_QUEUE_FULL");
        }
        return;
    }

    // 6. Notificação de término da fala (TTS) no PC
    if (cmd == "TTS:DONE") {
        setRobotState(captivePortal.isActive() ? STATE_PORTAL : STATE_IDLE);
        return;
    }

    // 7. Carinho na Cabeça (Touch Físico ou Virtual pelo Mouse/Botão)
    if (cmd == "CMD:PET") {
        touchSensor.triggerPetReaction(true);
        return;
    }

    // 8. Comandos Diretos de Tarefas e Memórias NVS pelo Painel Visual PC
    if (cmd.startsWith("CMD:TASK_ADD=")) {
        memoryManager.addTask(cmd.substring(13));
        toolsController.syncTasksToDisplay();
        return;
    }
    if (cmd.startsWith("CMD:TASK_DONE=")) {
        int id = cmd.substring(14).toInt();
        memoryManager.completeTask(id);
        toolsController.syncTasksToDisplay();
        return;
    }
    if (cmd.startsWith("CMD:TASK_DEL=")) {
        int id = cmd.substring(13).toInt();
        memoryManager.removeTask(id);
        toolsController.syncTasksToDisplay();
        return;
    }
    if (cmd == "CMD:TASK_CLEAR") {
        memoryManager.clearTasks(false);
        toolsController.syncTasksToDisplay();
        return;
    }
    if (cmd.startsWith("CMD:MEM_ADD=")) {
        memoryManager.addMemory(cmd.substring(12));
        return;
    }
    if (cmd.startsWith("CMD:MEM_DEL=")) {
        int idx = cmd.substring(12).toInt();
        memoryManager.removeMemory(idx);
        return;
    }
    if (cmd == "CMD:MEM_CLEAR") {
        memoryManager.clearMemories();
        return;
    }

    // 9. Comandos Diretos de Pomodoro pelo Painel PC
    if (cmd.startsWith("CMD:POMO_START=")) {
        String payload = cmd.substring(15);
        int s1 = payload.indexOf('|');
        int s2 = payload.lastIndexOf('|');
        int fMin = 25, bMin = 5;
        String goal = "Foco Total";
        if (s1 != -1 && s2 != -1 && s2 > s1) {
            fMin = payload.substring(0, s1).toInt();
            bMin = payload.substring(s1 + 1, s2).toInt();
            goal = payload.substring(s2 + 1);
        }
        String msg = pomodoroManager.start(fMin, bMin, goal);
        speakOutLoud(msg);
        return;
    }
    if (cmd == "CMD:POMO_STOP") {
        String msg = pomodoroManager.stop();
        Serial.printf("EVT:LOG=%s\n", msg.c_str());
        return;
    }

    // 9B. Comandos de Modo Relógio, Alarmes Recorrentes, Humor, Timer e Overlay
    if (cmd.startsWith("CMD:DESK_CLOCK=")) {
        bool on = cmd.substring(15).toInt() != 0;
        setDeskClockMode(on);
        return;
    }
    if (cmd.startsWith("CMD:ALARM_ADD=")) {
        String payload = cmd.substring(14);
        int p1 = payload.indexOf('|');
        int p2 = (p1 != -1) ? payload.indexOf('|', p1 + 1) : -1;
        int p3 = (p2 != -1) ? payload.indexOf('|', p2 + 1) : -1;
        if (p1 != -1) {
            int hh = payload.substring(0, p1).toInt();
            int mm = (p2 != -1) ? payload.substring(p1 + 1, p2).toInt() : payload.substring(p1 + 1).toInt();
            uint8_t mask = (p2 != -1 && p3 != -1) ? (uint8_t)payload.substring(p2 + 1, p3).toInt()
                         : (p2 != -1 ? (uint8_t)payload.substring(p2 + 1).toInt() : 0x7F);
            String lbl = (p3 != -1) ? payload.substring(p3 + 1) : "Despertador";
            String msg = alarmManager.addAlarm(hh, mm, mask, lbl);
            Serial.printf("EVT:LOG=%s\n", msg.c_str());
        }
        return;
    }
    if (cmd.startsWith("CMD:ALARM_DEL=")) {
        int id = cmd.substring(14).toInt();
        String msg = alarmManager.removeAlarm(id);
        Serial.printf("EVT:LOG=%s\n", msg.c_str());
        return;
    }
    if (cmd.startsWith("CMD:ALARM_TOGGLE=")) {
        String payload = cmd.substring(17);
        int sep = payload.indexOf('|');
        if (sep != -1) {
            int id = payload.substring(0, sep).toInt();
            bool en = payload.substring(sep + 1).toInt() != 0;
            String msg = alarmManager.toggleAlarm(id, en);
            Serial.printf("EVT:LOG=%s\n", msg.c_str());
        }
        return;
    }
    if (cmd == "CMD:ALARM_STOP") {
        alarmManager.stopRinging();
        return;
    }
    if (cmd == "CMD:ALARM_CLEAR") {
        String msg = alarmManager.clearAlarms();
        Serial.printf("EVT:LOG=%s\n", msg.c_str());
        return;
    }
    if (cmd == "CMD:MOOD_CARD") {
        personalityManager.showMoodCard();
        return;
    }
    if (cmd.startsWith("CMD:TIMER_START=")) {
        String payload = cmd.substring(16);
        int sep = payload.indexOf('|');
        int seg = (sep != -1) ? payload.substring(0, sep).toInt() : payload.toInt();
        String label = (sep != -1) ? payload.substring(sep + 1) : "Timer";
        label.trim();
        if (label.length() == 0) label = "Timer";
        seg = constrain(seg, 1, 86400);
        const String result = toolsController.toolDefinirTimer(seg, label);
        serialPrintf("EVT:LOG=%s\n", result.c_str());
        return;
    }
    if (cmd == "CMD:TIMER_STOP") {
        cancelActiveTimer();
        return;
    }
    if (cmd == "CMD:WIDGET_CLOSE") {
        if (!handlePriorityTapAction()) {
            displayHal.dismissOverlay();
            Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
        }
        return;
    }
    if (cmd == "CMD:TASKS_CARD") {
        toolsController.syncTasksToDisplay();
        displayHal.showTasksWidget();
        Serial.println("EVT:WIDGET={\"type\":\"TASKS\"}");
        return;
    }
    if (cmd.startsWith("CMD:IDENTITY=")) {
        String payload = cmd.substring(13);
        int sep = payload.indexOf('|');
        String name = (sep != -1) ? payload.substring(0, sep) : payload;
        String room = (sep != -1) ? payload.substring(sep + 1) : "LAN";
        nvsConfig.saveIdentity(name, room);
        meshManager.broadcastHello();
        sendTelemetryPacket();
        Serial.printf("EVT:LOG=[Mesh] Identidade salva: %s (%s)\n",
                      nvsConfig.getDeviceName().c_str(), nvsConfig.getDeviceRoom().c_str());
        return;
    }
    if (cmd.startsWith("CMD:MESH_KEY=")) {
        nvsConfig.saveMeshKey(cmd.substring(13));
        Serial.println("EVT:LOG=[Mesh] Chave de grupo LAN atualizada na Flash NVS.");
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:CAM_SENTINEL=")) {
        bool en = cmd.substring(17).toInt() != 0;
        cameraManager.setSentinelEnabled(en);
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:CAM_PATROL=")) {
        String payload = cmd.substring(15);
        int sep = payload.indexOf('|');
        bool en = ((sep != -1) ? payload.substring(0, sep) : payload).toInt() != 0;
        int intervalS = (sep != -1) ? payload.substring(sep + 1).toInt() : 10;
        cameraManager.setPatrolConfig(en, intervalS);
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:CAM_VIEW=")) {
        String camIdOrName = cmd.substring(13);
        camIdOrName.trim();
        if (!cameraManager.startViewByIdOrName(camIdOrName, "AO VIVO", "", CAM_VIEW_DEFAULT_TIMEOUT_MS)) {
            Serial.println("EVT:LOG=[Camera] Camera nao encontrada para exibicao.");
        }
        sendTelemetryPacket();
        return;
    }
    if (cmd == "CMD:CAM_STOP") {
        cameraManager.stopView(true);
        sendTelemetryPacket();
        return;
    }

    // 9E. Comandos Diretos de Áudio Físico, Microfone INMP441, VAD e TTS
    if (cmd == "CMD:LISTEN") {
        serialWriteLine("ERR:MANUAL_LISTEN_DISABLED");
        return;
    }
    if (cmd == "CMD:AUDIO_TEST") {
        voiceManager.runSpeakerDiagnostic();
        return;
    }
    if (cmd == "CMD:MIC_TEST") {
        voiceManager.runMicDiagnostic();
        return;
    }
    if (cmd.startsWith("CMD:MIC_VAD=")) {
        nvsConfig.saveMicVadEnabled(cmd.substring(12).toInt() != 0);
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:MIC_THRESH=")) {
        nvsConfig.saveMicVadThreshold(cmd.substring(15).toInt());
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:WAKE_THRESH=")) {
        nvsConfig.saveWakeThresholdPct(cmd.substring(16).toInt());
        serialPrintf("EVT:LOG=[Wake] Sensibilidade atualizada: %u%%\n", (unsigned)nvsConfig.getWakeThresholdPct());
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:TTS_VOICE=")) {
        nvsConfig.saveTtsVoice(cmd.substring(14));
        sendTelemetryPacket();
        return;
    }
    if (cmd.startsWith("CMD:SPEAK=") || cmd.startsWith("CMD:SAY=")) {
        const size_t prefixLen = cmd.startsWith("CMD:SAY=") ? 8U : 10U;
        String txt = cmd.substring(prefixLen);
        txt.trim();
        if (txt.length() > CMD_SAY_MAX_LEN) {
            txt = txt.substring(0, CMD_SAY_MAX_LEN);
        }
        if (txt.length() > 0) {
            displayHal.setSubtitle(txt);
            speakOutLoud(txt);
        }
        return;
    }
    if (cmd == "CMD:PET") {
        touchSensor.triggerPetReaction(true);
        return;
    }
    if (cmd.startsWith("CMD:LIVE_TEST=")) {
        String txt = cmd.substring(14);
        txt.trim();
        if (txt.length() > 0) {
            voiceManager.triggerLiveTextTest(txt);
        }
        return;
    }

    // 10. Controle de Estado
    if (cmd.startsWith("STATE:") || cmd.startsWith("CMD:STATE=")) {
        int idx = cmd.indexOf(':') != -1 && !cmd.startsWith("CMD:") ? cmd.indexOf(':') + 1 : cmd.indexOf('=') + 1;
        String st = cmd.substring(idx);
        RobotState next = stringToState(st);
        setRobotState(next);
        if (next == STATE_LISTEN) {
            sfxSynth.play(SFX_WAKE, 0.8f);
        }
        Serial.printf("OK:STATE=%s\n", stateToString(next));
        return;
    }

    // 11. Controle de Emoção / Expressão do Rosto 296x240
    if (cmd.startsWith("CMD:EMOTION=") || cmd.startsWith("EMOTION:")) {
        int idx = cmd.indexOf('=') != -1 ? cmd.indexOf('=') + 1 : cmd.indexOf(':') + 1;
        String emo = cmd.substring(idx);
        FaceEmotion parsed = stringToEmotion(emo);
        personalityManager.pinManualEmotion(parsed);
        setRobotEmotion(parsed);
        return;
    }

    // 12. Controle Direto de Cor RGB ou Nome
    if (cmd.startsWith("RGB:")) {
        const char* value = cmd.c_str() + 4;
        uint8_t rgb[3];
        for (size_t index = 0; index < 3; ++index) {
            char* end = nullptr;
            const long channel = strtol(value, &end, 10);
            if (end == value || channel < 0 || channel > 255 ||
                *end != (index < 2 ? ',' : '\0')) {
                serialWriteLine("ERR:RGB_INVALID");
                return;
            }
            rgb[index] = static_cast<uint8_t>(channel);
            value = index < 2 ? end + 1 : end;
        }
        ledController.setCustomColor(rgb[0], rgb[1], rgb[2], LED_MODE_SOLID);
        serialPrintf("OK:RGB=%u,%u,%u\n", rgb[0], rgb[1], rgb[2]);
        return;
    }

    if (cmd.startsWith("CMD:COLOR=")) {
        String payload = cmd.substring(10);
        int sep = payload.indexOf(',');
        bool applied = false;
        if (sep != -1) {
            ledController.setNamedColor(payload.substring(0, sep), payload.substring(sep + 1), &applied);
        } else {
            ledController.setNamedColor(payload, "solido", &applied);
        }
        if (!applied) serialWriteLine("ERR:LED_INVALID");
        return;
    }

    // 13. Limpeza de Histórico Gemini
    if (cmd == "CMD:CLEAR_HISTORY") {
        geminiBrain.clearHistory();
        return;
    }

    Serial.printf("UNKNOWN_CMD:%s\n", cmd.c_str());
}

String buildSafeBootStatusJson() {
    JsonDocument status;
    status["ok"] = true;
    status["safe_mode"] = true;
    status["state"] = "IDLE";
    status["device_id"] = nvsConfig.getDeviceId();
    status["wifi_ok"] = nvsConfig.isWifiConnected();
    status["ip"] = WiFi.localIP().toString();
    status["heap"] = ESP.getFreeHeap();
    status["psram"] = ESP.getFreePsram();
    status["abnormal_resets"] = rtcAbnormalResetCount;
    String body;
    serializeJson(status, body);
    return body;
}

static bool loadSafeBootLatch() {
    Preferences prefs;
    if (!prefs.begin("boot-recovery", true)) return false;
    const bool latched = prefs.getBool("safe", false);
    prefs.end();
    return latched;
}

static bool saveSafeBootLatch(bool latched) {
    Preferences prefs;
    if (!prefs.begin("boot-recovery", false)) return false;
    const bool saved = prefs.putBool("safe", latched) == 1;
    prefs.end();
    return saved;
}

static void handleSafeBootSerial(const String& line) {
    if (line == "PING") {
        serialWriteLine("PONG");
        serialWriteLine("EVT:PONG");
    } else if (line == "GET:STATUS" || line == "CMD:GET_STATUS") {
        const String body = buildSafeBootStatusJson();
        serialPrintf("EVT:TELEMETRY=%s\n", body.c_str());
    } else if (line == "CMD:SAFE_EXIT") {
        if (!saveSafeBootLatch(false)) {
            serialWriteLine("ERR:SAFE_MODE_PERSISTENCE");
            return;
        }
        rtcSafeBootLatched = false;
        rtcAbnormalResetCount = 0;
        serialWriteLine("EVT:LOG=[Safe] Reiniciando em modo normal.");
        Serial.flush();
        ESP.restart();
    } else if (line.startsWith("CFG:WIFI=")) {
        const int separator = line.indexOf('|', 9);
        if (separator <= 9) {
            serialWriteLine("ERR:WIFI_CONFIG");
            return;
        }
        const char* error = nvsConfig.stageWifi(line.substring(9, separator), line.substring(separator + 1));
        serialPrintf("EVT:WIFI_CONFIG=%s\n", error ? error : "pending");
    } else {
        serialWriteLine("ERR:SAFE_MODE");
    }
}

static void* allocateTlsMemory(size_t count, size_t elementSize) {
    if (elementSize != 0 && count > SIZE_MAX / elementSize) return nullptr;
    const size_t bytes = count * elementSize;
    constexpr size_t largeBufferBytes = 4096;
    constexpr uint32_t internalCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    constexpr uint32_t externalCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

    if (ESP.getPsramSize() == 0) {
        return heap_caps_calloc(count, elementSize, internalCaps);
    }
    const bool preferPsram = bytes >= largeBufferBytes;
    void* memory = heap_caps_calloc(count, elementSize, preferPsram ? externalCaps : internalCaps);
    return memory ? memory : heap_caps_calloc(count, elementSize, preferPsram ? internalCaps : externalCaps);
}

void setup() {
    Serial.setRxBufferSize(SERIAL_RX_BUF_SIZE);
    Serial.begin(SERIAL_BAUD_RATE);
    if (mbedtls_platform_set_calloc_free(allocateTlsMemory, heap_caps_free) != 0) {
        Serial.println("EVT:LOG=[TLS] Falha ao configurar alocador.");
    }
    serialIoInit();
    delay(300);

    Serial.println("\n==============================================");
    Serial.println("   ROBO CIBORGUE ESP32-S3 (CEREBRO AUTONOMO)  ");
    Serial.println("==============================================");

    const esp_reset_reason_t resetReason = esp_reset_reason();
    if (rtcBootMagic != RTC_BOOT_MAGIC) {
        rtcBootMagic = RTC_BOOT_MAGIC;
        rtcAbnormalResetCount = 0;
        rtcSafeBootLatched = false;
    }
    if (isAbnormalResetReason(resetReason)) {
        if (rtcAbnormalResetCount < 255) rtcAbnormalResetCount++;
    } else {
        rtcAbnormalResetCount = 0;
    }
    const bool savedSafeMode = loadSafeBootLatch();
    safeBootActive = rtcAbnormalResetCount >= 2 || rtcSafeBootLatched || savedSafeMode;
    if (safeBootActive) {
        rtcSafeBootLatched = true;
        if (!savedSafeMode && !saveSafeBootLatch(true)) {
            serialWriteLine("EVT:LOG=[Safe] Falha ao gravar persistencia do modo seguro.");
        }
    }

    Serial.printf("EVT:LOG=Boot motivo=%s resets_anormais=%u heap_livre=%uKB maior_bloco=%uKB psram=%uKB\n",
                  resetReasonToString(resetReason),
                  (unsigned)rtcAbnormalResetCount,
                  (unsigned)(ESP.getFreeHeap() / 1024),
                  (unsigned)(ESP.getMaxAllocHeap() / 1024),
                  (unsigned)(ESP.getFreePsram() / 1024));

    nvsConfig.begin();
    const uint8_t bootBrightness = safeBootActive ? min(uint8_t{90}, nvsConfig.getTftBrightness())
                                                  : nvsConfig.getTftBrightness();
    if (safeBootActive) {
        displayHal.begin(bootBrightness);
        setRobotState(STATE_IDLE);
        displayHal.setNetBadge("SAFE");
        wifiApiServer.enableDiagnosticOnly();
        if (nvsConfig.hasWifiCredentials()) nvsConfig.triggerAsyncReconnect();
        serialWriteLine("EVT:LOG=Modo seguro ativo. Somente diagnostico e configuracao.");
        return;
    }

    timers.begin();
    if (!reminders.begin()) serialWriteLine("EVT:LOG=[Agenda] Lembretes indisponiveis.");
    GeminiTlsClient::begin();
    bleSettings.releaseBtMemoryIfDisabled();
    ledController.begin();
    displayHal.begin(bootBrightness);
    audioHal.begin();
    sfxSynth.begin();
    voiceManager.begin();
    aiJobQueue.begin();
    memoryManager.begin();
    touchSensor.begin();
    personalityManager.begin();
    alarmManager.begin();
    powerManager.begin();
    cameraManager.begin();

    sfxSynth.play(SFX_BOOT);

    // Inicia task de animação em segundo plano no Core 1 (deixa Core 0 livre para Wi-Fi e áudio I2S)
    xTaskCreatePinnedToCore(animTask, "AnimTask", 8192, NULL, 1, NULL, 1);

    if (nvsConfig.hasWifiCredentials() && nvsConfig.connectWifi(WIFI_BOOT_CONNECT_TIMEOUT_MS)) {
        displayHal.setNetBadge("");
        wifiApiServer.ensureStaServicesStarted();
        bleSettings.setPortalSuspended(false);
    } else {
        Serial.println("EVT:LOG=Sem Wi-Fi ativo no boot -> Abrindo Portal Cativo 'Ciborgue-Setup'...");
        captivePortal.startPortal(false);
    }

    meshManager.setDialogResponder([](const String& peer, const String& topic, const String& prev, int turn, int maxT) {
        return geminiBrain.askShortDialog(peer, topic, prev, turn, maxT);
    });
    meshManager.begin();

    if (!captivePortal.isActive()) {
        setRobotState(STATE_IDLE);
    }
    setRobotEmotion(EMO_NEUTRAL);
    toolsController.syncTasksToDisplay();
    sendTelemetryPacket();
    memoryManager.emitAllSyncPackets();
    alarmManager.emitAlarmsPacket();
    personalityManager.emitPersonalityPacket();
    meshManager.emitPeersPacket();
}

void loop() {
    // 1. Leitura Serial assíncrona caractere a caractere (buffer 4 KB, limite 2 KB sem truncar silenciosamente)
    while (Serial.available() > 0) {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r') {
            if (serialLineOverflow) {
                serialPos = 0;
                serialLineOverflow = false;
                serialWriteLine("ERR:CMD_TOO_LONG");
            } else if (serialPos > 0) {
                serialBuffer[serialPos] = '\0';
                String line(serialBuffer);
                serialPos = 0;
                line.trim();
                if (line == "CMD:GET_TLS_FINGERPRINT") {
                    if (lanTlsIdentity.ensure()) {
                        serialPrintf("EVT:LAN_PAIR=%s,%s\n", lanTlsIdentity.sha256Fingerprint(),
                                     nvsConfig.getDeviceToken().c_str());
                    } else {
                        serialWriteLine("ERR:TLS_IDENTITY_UNAVAILABLE");
                    }
                } else if (line == "CMD:AUTHORIZE_AP_SETUP") {
                    captivePortal.authorizeFirstPasswordChange();
                } else if (line == "CMD:GET_AP_PASS") {
                    serialPrintf("EVT:AP_PASS=%s\n", nvsConfig.getApPassword().c_str());
                } else if (safeBootActive) {
                    handleSafeBootSerial(line);
                } else {
                    processSerialCommand(line);
                }
            }
        } else if (!serialLineOverflow) {
            if (serialPos < SERIAL_MAX_CMD_LEN && serialPos < sizeof(serialBuffer) - 1) {
                serialBuffer[serialPos++] = c;
            } else {
                serialLineOverflow = true;
                serialPos = 0;
            }
        }
    }

    if (safeBootActive) {
        nvsConfig.loopMaintainWifi();
        wifiApiServer.handleClient();
        displayHal.update();
        delay(10);
        return;
    }

    // 2. Verificação e sincronia de Timers agendados pelo usuário
    const uint32_t timerNow = millis();
    const RobotTimer due = timers.takeDue(timerNow);
    if (due.active) {
        powerManager.registerActivity();
        setRobotState(STATE_ALERT);
        setRobotEmotion(EMO_SURPRISED);
        sfxSynth.play(SFX_ALERT);
        alertStartMillis = timerNow;
        serialPrintf("EVT:TIMER_DONE=%lu\n", static_cast<unsigned long>(due.id));
        speakOutLoud(String("Atencao! O seu timer terminou: ") + due.label);
        sendTelemetryPacket();
    }
    if (due.active || (timerNow - lastTimerSyncMillis) >= 1000UL) {
        lastTimerSyncMillis = timerNow;
        const RobotTimer next = timers.next(timerNow);
        const unsigned remaining = next.active && !millisDeadlineReached(timerNow, next.targetMillis)
            ? (next.targetMillis - timerNow) / 1000U : 0;
        displayHal.syncTimer(next.active, remaining, max(1UL, next.durationSec), next.label);
        if (due.active) serialPrintf("EVT:TIMER=%u,%s\n", remaining, next.label.c_str());
    }

    if (currentState == STATE_ALERT && !alarmManager.isRinging() && alertStartMillis > 0 && (millis() - alertStartMillis > 6000)) {
        alertStartMillis = 0;
        if (!voiceManager.isListening()) {
            setRobotState(captivePortal.isActive() ? STATE_PORTAL : STATE_IDLE);
            setRobotEmotion(EMO_NEUTRAL);
        }
    }

    // 3. Sensores, Alarmes, Personalidade, Pomodoro, Sono Inteligente e Portal Cativo
    static uint32_t lastReminderCheck = 0;
    if (timerNow - lastReminderCheck >= 1000U) {
        lastReminderCheck = timerNow;
        JsonDocument reminderReport;
        String labels;
        if (reminders.collectDue(time(nullptr), reminderReport, labels)) {
            String body;
            serializeJson(reminderReport, body);
            serialPrintf("EVT:REMINDERS_DUE=%s\n", body.c_str());
            powerManager.registerActivity();
            setRobotState(STATE_ALERT);
            setRobotEmotion(EMO_SURPRISED);
            sfxSynth.play(SFX_ALERT);
            alertStartMillis = timerNow;
            speakOutLoud(String("Lembretes: ") + labels);
            sendTelemetryPacket();
        }
    }
    touchSensor.update();
    alarmManager.update();
    pomodoroManager.update();
    powerManager.update(currentState, timers.next(millis()));
    personalityManager.update(powerManager.getStage(), captivePortal.isActive() || alarmManager.isRinging() || displayHal.hasActiveCard() || displayHal.isDeskClockActive());
    captivePortal.update();
    cameraManager.update();
    meshManager.update();

    // 4. Manutenção Wi-Fi resiliente (backoff exponencial), servidor HTTP/UDP e chirps ociosos
    nvsConfig.loopMaintainWifi();
    bool wifiNowConnected = false;
    if (nvsConfig.consumeWifiTransition(wifiNowConnected)) {
        if (wifiNowConnected) {
            Serial.println("EVT:NET=ONLINE");
            geminiBrain.resetCircuit();
            if (!captivePortal.isActive()) {
                displayHal.setNetBadge("");
            }
            wifiApiServer.ensureStaServicesStarted();
            meshManager.broadcastHello();
            sfxSynth.play(SFX_ONLINE);
        } else {
            Serial.println("EVT:NET=OFFLINE");
            if (!captivePortal.isActive()) {
                displayHal.setNetBadge("OFFLINE");
            }
            sfxSynth.play(SFX_OFFLINE);
        }
        sendTelemetryPacket();
    }

    wifiApiServer.handleClient();
    bleSettings.update();

    if (!bootStabilityCleared && millis() >= 30000UL) {
        bootStabilityCleared = true;
        rtcAbnormalResetCount = 0;
    }

    if (gTelemetryPending.exchange(false) || (millis() - lastTelemetryMillis > 5000)) {
        lastTelemetryMillis = millis();
        sendTelemetryPacket();
    }

    delay(5);
}
