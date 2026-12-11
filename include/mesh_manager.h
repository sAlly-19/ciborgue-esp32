#ifndef CIBORGUE_MESH_MANAGER_H
#define CIBORGUE_MESH_MANAGER_H

#include <Arduino.h>
#include <algorithm>
#include <atomic>
#include <new>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoJson.h>
#include <mbedtls/md.h>
#include <esp_system.h>
#include <functional>
#include <vector>
#include "config.h"
#include "robot_types.h"
#include "nvs_config.h"
#include "led_controller.h"
#include "display_hal.h"
#include "pomodoro_manager.h"
#include "alarm_manager.h"
#include "sfx_synth.h"

extern void setRobotEmotion(FaceEmotion newEmotion);
extern void notifyUserActivity();
extern void speakOutLoud(const String& text);

struct MeshPeer {
    String id;
    String name;
    String room;
    String ip;
    String state;
    String emotion;
    int rssi = 0;
    unsigned long lastSeenMs = 0;
    bool authenticated = false;
};

struct PendingMeshDialog {
    bool active = false;
    String fromId = "";
    String fromName = "";
    String topic = "";
    String prevMsg = "";
    int turn = 1;
    int maxTurns = MESH_MAX_DIALOG_TURNS;
};

class MeshManager {
public:
    using DialogResponderFn = std::function<String(const String& peerName, const String& topic,
                                                   const String& prevMsg, int turn, int maxTurns)>;

private:
    NvsConfigManager& nvs;
    LedController& led;
    DisplayHAL& display;
    PomodoroManager& pomodoro;
    AlarmManager& alarms;
    SfxSynth& sfx;
    volatile RobotState& currentState;
    FaceEmotion& currentEmotion;

    WiFiUDP udp;
    bool udpStarted = false;
    enum class WorkKind { Action, Reply };
    struct Work {
        WorkKind kind;
        String json;
        String target;
    };
    TaskHandle_t loopOwner = nullptr;
    QueueHandle_t workQueue = nullptr;
    SemaphoreHandle_t snapshotMutex = nullptr;
    String publishedPeers = "[]";
    int publishedPeerCount = 0;

    bool queueWork(WorkKind kind, JsonVariantConst packet, const String& target = "") {
        if (!workQueue || !nvs.isWifiConnected()) return false;
        auto* work = new (std::nothrow) Work{kind, "", target};
        if (!work) return false;
        const size_t bytes = measureJson(packet);
        if (bytes == 0 || bytes > MaxDatagramBytes || !work->json.reserve(bytes) ||
            serializeJson(packet, work->json) != bytes ||
            xQueueSend(workQueue, &work, 0) != pdPASS) {
            delete work;
            return false;
        }
        return true;
    }

    void drainWork() {
        if (!workQueue) return;
        Work* work = nullptr;
        for (int index = 0; index < 4 && xQueueReceive(workQueue, &work, 0) == pdPASS; ++index) {
            if (nvs.isWifiConnected()) {
                JsonDocument packet;
                if (!deserializeJson(packet, work->json) && packet.is<JsonObject>()) {
                    if (work->kind == WorkKind::Reply) {
                        sendUdpPacket(packet, work->target);
                    } else {
                        bool applied = false;
                        handleApiActionOnLoop(packet.as<JsonObjectConst>(), applied);
                        if (!applied) serialWriteLine("EVT:LOG=[Mesh] Acao enfileirada rejeitada.");
                    }
                }
            }
            delete work;
        }
    }

    std::vector<MeshPeer> peers;
    String seenMsgIds[32];
    uint8_t seenCursor = 0;
    unsigned long lastHelloSentMs = 0;
    unsigned long lastHelloReplyMs = 0;
    unsigned long lastPeerPruneMs = 0;
    unsigned long lastDialogMs = 0;
    PendingMeshDialog pendingDialog;
    DialogResponderFn dialogResponder;

    static String generateMsgId() {
        uint32_t a = esp_random();
        uint16_t b = (uint16_t)(esp_random() & 0xFFFFU);
        char buf[14];
        snprintf(buf, sizeof(buf), "%06lx%04x", (unsigned long)(a & 0xFFFFFFUL), (unsigned)b);
        return String(buf);
    }

    bool markOrCheckSeen(const String& msgId) {
        if (msgId.length() == 0) return false;
        for (const auto& id : seenMsgIds) {
            if (id == msgId) return true;
        }
        seenMsgIds[seenCursor] = msgId;
        seenCursor = (uint8_t)((seenCursor + 1) % 32);
        return false;
    }

    static constexpr size_t MaxDatagramBytes = 1400;

    String computeSig(const String& payload) const {
        const String key = nvs.getMeshKey();
        if (key.isEmpty() || payload.isEmpty()) return "";
        const auto* algorithm = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
        unsigned char digest[32];
        if (!algorithm || mbedtls_md_hmac(algorithm,
                reinterpret_cast<const unsigned char*>(key.c_str()), key.length(),
                reinterpret_cast<const unsigned char*>(payload.c_str()), payload.length(),
                digest) != 0) return "";

        char hex[65];
        for (size_t i = 0; i < sizeof(digest); ++i) {
            snprintf(hex + i * 2, 3, "%02x", static_cast<unsigned>(digest[i]));
        }
        return String(hex);
    }

    bool verifyPacket(const String& payload, const String& signature) const {
        if (signature.length() != 64) return false;
        const String expected = computeSig(payload);
        if (expected.length() != 64) return false;
        uint8_t diff = 0;
        for (size_t i = 0; i < 64; ++i) diff |= signature[i] ^ expected[i];
        return diff == 0;
    }

    bool isTargetForMe(const String& target) const {
        if (target.length() == 0 || target == "*") return true;
        if (target.equalsIgnoreCase(nvs.getDeviceId())) return true;
        if (target.equalsIgnoreCase(nvs.getDeviceName())) return true;
        return false;
    }

    void ensureUdpStarted() {
        if (udpStarted || !nvs.isWifiConnected()) return;
        if (udp.begin(MESH_UDP_PORT)) {
            udpStarted = true;
            Serial.printf("EVT:LOG=[Mesh] UDP Multi-Ciborgue ativo na porta %d (ID=%s).\n",
                          MESH_UDP_PORT, nvs.getDeviceId().c_str());
        }
    }

    void sendUdpPacket(JsonDocument& doc, const String& targetId = "*", const String& directIp = "", bool legacyPresence = false) {
        if (!nvs.isWifiConnected()) return;
        ensureUdpStarted();
        if (!udpStarted) return;

        doc["v"] = 2;
        if (doc["msg_id"].isNull() || String(doc["msg_id"] | "").length() == 0) {
            doc["msg_id"] = generateMsgId();
        }
        doc["from"] = nvs.getDeviceId();
        doc["from_name"] = nvs.getDeviceName();
        doc["to"] = targetId.length() > 0 ? targetId : String("*");
        if (!doc["hops"].is<int>()) {
            doc["hops"] = 1;
        }

        String body;
        serializeJson(doc, body);
        const String signature = computeSig(body);
        const bool hello = String(doc["type"] | "") == "HELLO";
        String payload;
        if (signature.isEmpty() || legacyPresence) {
            if (!hello) return;
            doc["v"] = 1;
            serializeJson(doc, payload);
            doc["v"] = 2;
        } else {
            JsonDocument envelope;
            envelope["v"] = 2;
            envelope["payload"] = body;
            envelope["sig"] = signature;
            serializeJson(envelope, payload);
        }
        if (payload.length() > MaxDatagramBytes) return;

        // Marca o proprio msg_id como visto antes do broadcast para evitar loop em multicast/broadcast
        markOrCheckSeen(doc["msg_id"] | "");

        if (directIp.length() > 0 && directIp != "127.0.0.1") {
            IPAddress dst;
            if (dst.fromString(directIp)) {
                udp.beginPacket(dst, MESH_UDP_PORT);
                udp.print(payload);
                udp.endPacket();
                return;
            }
        }

        if (targetId.length() > 0 && targetId != "*") {
            for (const auto& p : peers) {
                if (p.id.equalsIgnoreCase(targetId) && p.ip.length() > 0 && p.ip != "127.0.0.1") {
                    IPAddress dst;
                    if (dst.fromString(p.ip)) {
                        udp.beginPacket(dst, MESH_UDP_PORT);
                        udp.print(payload);
                        udp.endPacket();
                        return;
                    }
                }
            }
        }

        IPAddress bcast = WiFi.broadcastIP();
        udp.beginPacket(bcast, MESH_UDP_PORT);
        udp.print(payload);
        udp.endPacket();

        IPAddress globalBcast(255, 255, 255, 255);
        if (bcast != globalBcast) {
            udp.beginPacket(globalBcast, MESH_UDP_PORT);
            udp.print(payload);
            udp.endPacket();
        }
    }

    void upsertPeer(JsonObjectConst pkt, const String& senderIp, bool authenticated) {
        String id = pkt["from"] | "";
        id.trim();
        if (id.length() == 0 || id == nvs.getDeviceId()) return;

        String name = pkt["name"] | (pkt["from_name"] | id);
        String room = pkt["room"] | "LAN";
        const String& ip = senderIp;
        String st = pkt["state"] | "IDLE";
        String emo = pkt["emotion"] | "NEUTRAL";
        int rssi = pkt["rssi"] | 0;
        unsigned long now = millis();

        bool changed = false;
        for (auto& p : peers) {
            if (p.id == id) {
                if (p.authenticated && !authenticated) return;
                changed = p.authenticated != authenticated;
                p.authenticated = authenticated;
                if (p.name != name || p.room != room || p.ip != ip || p.state != st || p.emotion != emo) {
                    changed = true;
                }
                p.name = name;
                p.room = room;
                p.ip = ip;
                p.state = st;
                p.emotion = emo;
                p.rssi = rssi;
                p.lastSeenMs = now;
                if (changed) publishPeers();
                return;
            }
        }

        if ((int)peers.size() >= MESH_MAX_PEERS) {
            auto victim = std::find_if(peers.begin(), peers.end(),
                                       [](const MeshPeer& p) { return !p.authenticated; });
            if (victim == peers.end()) {
                if (!authenticated) return;
                victim = peers.begin();
            }
            peers.erase(victim);
        }
        MeshPeer peer;
        peer.id = id;
        peer.authenticated = authenticated;
        peer.name = name;
        peer.room = room;
        peer.ip = ip;
        peer.state = st;
        peer.emotion = emo;
        peer.rssi = rssi;
        peer.lastSeenMs = now;
        peers.push_back(peer);
        publishPeers();
    }

    static const char* rpsChoiceName(uint32_t idx) {
        switch (idx % 3) {
            case 0: return "Pedra";
            case 1: return "Papel";
            default: return "Tesoura";
        }
    }

    static int rpsChoiceIndex(String s) {
        s.toLowerCase();
        s.trim();
        if (s.indexOf("pedra") >= 0) return 0;
        if (s.indexOf("papel") >= 0) return 1;
        if (s.indexOf("tesoura") >= 0) return 2;
        return -1;
    }

    void executeEmotionChain(const String& emoStr) {
        notifyUserActivity();
        FaceEmotion emo = stringToEmotion(emoStr);
        setRobotEmotion(emo);
        switch (emo) {
            case EMO_HAPPY:     sfx.play(SFX_HAPPY); break;
            case EMO_LOVE:      sfx.play(SFX_LOVE); break;
            case EMO_SURPRISED: sfx.play(SFX_SURPRISED); break;
            case EMO_ANGRY:     sfx.play(SFX_ANGRY); break;
            default:            sfx.play(SFX_WAKE); break;
        }
    }

    void executeIntercom(const String& fromName, const String& msg) {
        String cleanFrom = fromName.length() > 0 ? fromName : String("Colega LAN");
        String cleanMsg = msg;
        cleanMsg.trim();
        if (cleanMsg.length() == 0) return;

        notifyUserActivity();
        display.showIntercomWidget(cleanFrom, cleanMsg, 9000UL);
        sfx.play(SFX_WAKE);

        JsonDocument evt;
        evt["from"] = cleanFrom;
        evt["message"] = cleanMsg;
        String out;
        serializeJson(evt, out);
        Serial.printf("EVT:INTERCOM=%s\n", out.c_str());

        JsonDocument w;
        w["type"] = "INTERCOM";
        w["from"] = cleanFrom;
        w["message"] = cleanMsg;
        String wOut;
        serializeJson(w, wOut);
        Serial.printf("EVT:WIDGET=%s\n", wOut.c_str());

        speakOutLoud(String("Recado de ") + cleanFrom + ": " + cleanMsg);
    }

    void executeSquadSync(const String& kind, JsonObjectConst pkt) {
        notifyUserActivity();
        JsonObjectConst data = pkt["data"].as<JsonObjectConst>();
        if (kind == "pomo_start") {
            int focus = data["focus"] | (pkt["focus"] | 25);
            int brk = data["break"] | (pkt["break"] | 5);
            String msg = pomodoro.start(focus, brk, "Squad Foco");
            speakOutLoud(msg);
        } else if (kind == "alarm_stop") {
            alarms.stopRinging();
            Serial.println("EVT:LOG=[Mesh] Alarmes silenciados via Squad Sync.");
        } else if (kind == "cam_alert") {
            String cam = data["camera"] | (pkt["camera"] | "");
            String summary = data["summary"] | (pkt["summary"] | "");
            String txt = summary.length() > 0 ? summary : (cam.length() > 0 ? String("Alerta em ") + cam : String("Alerta LAN"));
            setRobotEmotion(EMO_SURPRISED);
            sfx.play(SFX_ALERT);
            display.showIntercomWidget("ALERTA LAN", txt, 8000UL);
            speakOutLoud(String("Alerta na rede: ") + txt);
        }
    }

    void executeChoreo(const String& mode, const String& fromName, const String& peerChoice,
                       bool localBroadcast, const String& preRolledChoice = "") {
        notifyUserActivity();
        String m = mode;
        m.toLowerCase();
        m.trim();
        if (m == "wave_rgb") {
            led.setCustomColor(0, 255, 255, LED_MODE_RAINBOW);
            setRobotEmotion(EMO_EXCITED);
            sfx.play(SFX_HAPPY);
        } else if (m == "eye_pass") {
            display.showEyePassWidget(1, 3500UL);
            sfx.play(SFX_WINK);
            Serial.println("EVT:WIDGET={\"type\":\"EYE_PASS\",\"direction\":1}");
        } else if (m == "rps_game") {
            int myIdx = rpsChoiceIndex(preRolledChoice);
            if (myIdx < 0) myIdx = (int)(esp_random() % 3);
            String myChoice = rpsChoiceName(myIdx);
            String line1 = String("Sua jogada: ") + myChoice;
            String line2 = "Sinal enviado ao Squad";

            int peerIdx = rpsChoiceIndex(peerChoice);
            if (peerIdx >= 0) {
                const char* outcome = "Empate!";
                if ((myIdx == 0 && peerIdx == 2) || (myIdx == 1 && peerIdx == 0) || (myIdx == 2 && peerIdx == 1)) {
                    outcome = "Vitoria!";
                } else if (myIdx != peerIdx) {
                    outcome = "Derrota!";
                }
                String who = fromName.length() > 0 ? fromName : String("Colega");
                line1 = String("Voce: ") + myChoice;
                line2 = who + ": " + rpsChoiceName(peerIdx) + " - " + outcome;
            }
            display.showMinigameWidget("PEDRA-PAPEL-TESOURA", line1, line2, 6000UL);
            sfx.play(SFX_HAPPY);

            JsonDocument w;
            w["type"] = "MINIGAME";
            w["title"] = "PEDRA-PAPEL-TESOURA";
            w["line1"] = line1;
            w["line2"] = line2;
            String wOut;
            serializeJson(w, wOut);
            Serial.printf("EVT:WIDGET=%s\n", wOut.c_str());

            if (localBroadcast) {
                // Propaga a jogada escolhida caso tenha sido iniciada pelo firmware
                JsonDocument pkt;
                pkt["type"] = "CHOREO";
                pkt["mode"] = "rps_game";
                pkt["choice"] = myChoice;
                sendUdpPacket(pkt, "*");
            }
        }
    }

    void handleIncomingPacket(JsonObjectConst pkt, const String& senderIp, bool authenticated) {
        String src = pkt["from"] | "";
        src.trim();
        if (src.length() == 0 || src == nvs.getDeviceId()) return;

        String ptype = pkt["type"] | "";
        ptype.toUpperCase();
        if (!authenticated) {
            if (ptype == "HELLO") upsertPeer(pkt, senderIp, false);
            return;
        }

        const String msgId = pkt["msg_id"] | "";
        if (msgId.isEmpty() || markOrCheckSeen(msgId)) return;
        String target = pkt["to"] | "*";

        if (ptype == "HELLO") {
            upsertPeer(pkt, senderIp, true);
            bool isReply = pkt["reply"] | false;
            unsigned long now = millis();
            if (!isReply && (now - lastHelloReplyMs >= 2000UL)) {
                lastHelloReplyMs = now;
                broadcastHello(true, senderIp);
            }
            return;
        }

        if (!isTargetForMe(target)) return;

        String fromName = pkt["from_name"] | src;
        if (ptype == "EMOTION_CHAIN") {
            executeEmotionChain(pkt["emotion"] | "HAPPY");
        } else if (ptype == "INTERCOM") {
            executeIntercom(fromName, pkt["message"] | "");
        } else if (ptype == "SQUAD_SYNC") {
            executeSquadSync(pkt["kind"] | "", pkt);
        } else if (ptype == "CHOREO") {
            executeChoreo(pkt["mode"] | "wave_rgb", fromName, pkt["choice"] | "", false);
        } else if (ptype == "DIALOG_TURN") {
            int turn = pkt["turn"] | 1;
            int maxTurns = constrain((int)(pkt["max_turns"] | MESH_MAX_DIALOG_TURNS), 1, MESH_MAX_DIALOG_TURNS);
            if (turn > maxTurns) return;
            unsigned long now = millis();
            if (turn == 1 && lastDialogMs > 0 && (now - lastDialogMs) < MESH_DIALOG_COOLDOWN_MS) {
                return;
            }
            lastDialogMs = now;
            pendingDialog.active = true;
            pendingDialog.fromId = src;
            pendingDialog.fromName = fromName;
            pendingDialog.topic = pkt["topic"] | "como esta o dia hoje";
            pendingDialog.prevMsg = pkt["message"] | "";
            pendingDialog.turn = turn;
            pendingDialog.maxTurns = maxTurns;
        }
    }

public:
    MeshManager(NvsConfigManager& n, LedController& l, DisplayHAL& d,
                PomodoroManager& pomo, AlarmManager& alm, SfxSynth& s,
                volatile RobotState& st, FaceEmotion& emo)
        : nvs(n), led(l), display(d), pomodoro(pomo), alarms(alm), sfx(s),
          currentState(st), currentEmotion(emo) {}

    void begin() {
        loopOwner = xTaskGetCurrentTaskHandle();
        workQueue = xQueueCreate(6, sizeof(Work*));
        snapshotMutex = xSemaphoreCreateMutex();
        if (!workQueue || !snapshotMutex) {
            serialWriteLine("EVT:LOG=[Mesh] Fila ou snapshot indisponivel.");
        }
        ensureUdpStarted();
        if (nvs.isWifiConnected()) {
            broadcastHello();
        }
    }

    void setDialogResponder(DialogResponderFn fn) {
        dialogResponder = fn;
    }

    void broadcastHello(bool isReply = false, const String& directIp = "") {
        if (!nvs.isWifiConnected()) return;
        JsonDocument pkt;
        pkt["type"] = "HELLO";
        pkt["name"] = nvs.getDeviceName();
        pkt["room"] = nvs.getDeviceRoom();
        pkt["ip"] = WiFi.localIP().toString();
        pkt["state"] = stateToString(currentState);
        pkt["emotion"] = emotionToString(currentEmotion);
        pkt["rssi"] = WiFi.RSSI();
        if (isReply) {
            pkt["reply"] = true;
        }
        sendUdpPacket(pkt, "*", directIp);
        if (!isReply && nvs.getMeshKey().length() > 0) {
            sendUdpPacket(pkt, "*", directIp, true);
        }
        lastHelloSentMs = millis();
    }

    int getPeerCount() const {
        if (!snapshotMutex || xSemaphoreTake(snapshotMutex, portMAX_DELAY) != pdTRUE) return 0;
        const int count = publishedPeerCount;
        xSemaphoreGive(snapshotMutex);
        return count;
    }

    String getPeersJson() const {
        if (!snapshotMutex || xSemaphoreTake(snapshotMutex, portMAX_DELAY) != pdTRUE) return "[]";
        const String snapshot = publishedPeers;
        xSemaphoreGive(snapshotMutex);
        return snapshot;
    }

private:
    void publishPeers() {
        JsonDocument doc;
        JsonArray arr = doc.to<JsonArray>();
        for (const auto& p : peers) {
            JsonObject o = arr.add<JsonObject>();
            o["id"] = p.id;
            o["name"] = p.name;
            o["room"] = p.room;
            o["ip"] = p.ip;
            o["state"] = p.state;
            o["emotion"] = p.emotion;
            o["rssi"] = p.rssi;
            o["authenticated"] = p.authenticated;
        }
        String out;
        serializeJson(doc, out);
        if (!snapshotMutex || xSemaphoreTake(snapshotMutex, portMAX_DELAY) != pdTRUE) return;
        publishedPeers = out;
        publishedPeerCount = peers.size();
        xSemaphoreGive(snapshotMutex);
        emitPeersPacket();
    }

public:
    void emitPeersPacket() const {
        Serial.printf("EVT:MESH=%s\n", getPeersJson().c_str());
    }

    String handleApiAction(JsonObjectConst req, bool& okOut) {
        if (loopOwner && xTaskGetCurrentTaskHandle() == loopOwner) {
            return handleApiActionOnLoop(req, okOut);
        }
        okOut = queueWork(WorkKind::Action, req);
        return okOut ? "Acao enfileirada na malha." : "Fila da malha indisponivel ou ocupada.";
    }

private:
    String handleApiActionOnLoop(JsonObjectConst req, bool& okOut) {
        okOut = true;
        String action = req["action"] | "";
        action.toLowerCase();
        action.trim();
        String target = req["target"] | "*";
        if (target.length() == 0) target = "*";
        String msgId = req["msg_id"] | "";
        msgId.trim();

        if (action == "discover") {
            broadcastHello();
            return String("Varredura Multi-Ciborgue enviada (") + String(peers.size()) + " peer(s) na LAN).";
        }

        if (nvs.getMeshKey().isEmpty()) {
            okOut = false;
            return "Configure a chave da malha antes de enviar comandos.";
        }
        if (target != "*" && !isTargetForMe(target)) {
            auto peer = std::find_if(peers.begin(), peers.end(), [&target](const MeshPeer& p) {
                return p.id.equalsIgnoreCase(target) || p.name.equalsIgnoreCase(target);
            });
            if (peer != peers.end() && !peer->authenticated) {
                okOut = false;
                return "Peer legado: apenas presenca.";
            }
        }

        if (msgId.length() > 0 && markOrCheckSeen(msgId)) {
            return "Acao LAN ja aplicada (deduplicada).";
        }

        if (action == "emotion") {
            String emo = req["emotion"] | "HAPPY";
            emo.toUpperCase();
            JsonDocument pkt;
            pkt["type"] = "EMOTION_CHAIN";
            if (msgId.length() > 0) pkt["msg_id"] = msgId;
            pkt["emotion"] = emo;
            sendUdpPacket(pkt, target);
            if (isTargetForMe(target)) {
                executeEmotionChain(emo);
            }
            return String("Contagio emocional '") + emo + "' enviado.";
        }

        if (action == "intercom") {
            String msg = req["message"] | "";
            msg.trim();
            if (msg.length() == 0) {
                okOut = false;
                return "Mensagem de intercomunicador vazia.";
            }
            if (msg.length() > 160) msg = msg.substring(0, 160);
            JsonDocument pkt;
            pkt["type"] = "INTERCOM";
            if (msgId.length() > 0) pkt["msg_id"] = msgId;
            pkt["message"] = msg;
            sendUdpPacket(pkt, target);
            if (isTargetForMe(target)) {
                executeIntercom(nvs.getDeviceName(), msg);
            }
            return String("Recado enviado: ") + msg;
        }

        if (action == "squad_sync") {
            String kind = req["kind"] | "";
            kind.trim();
            JsonDocument pkt;
            pkt["type"] = "SQUAD_SYNC";
            if (msgId.length() > 0) pkt["msg_id"] = msgId;
            pkt["kind"] = kind;
            JsonObject data = pkt["data"].to<JsonObject>();
            if (req["focus"].is<int>()) data["focus"] = req["focus"].as<int>();
            if (req["break"].is<int>()) data["break"] = req["break"].as<int>();
            if (req["camera"].is<const char*>()) data["camera"] = req["camera"].as<String>();
            if (req["summary"].is<const char*>()) data["summary"] = req["summary"].as<String>();
            sendUdpPacket(pkt, target);
            if (isTargetForMe(target)) {
                executeSquadSync(kind, req);
            }
            return String("Rotina em Squad '") + kind + "' sincronizada.";
        }

        if (action == "dialog") {
            unsigned long now = millis();
            if (lastDialogMs > 0 && (now - lastDialogMs) < MESH_DIALOG_COOLDOWN_MS) {
                unsigned long waitS = (MESH_DIALOG_COOLDOWN_MS - (now - lastDialogMs)) / 1000UL;
                okOut = false;
                return String("Aguarde ") + String(waitS) + "s antes de iniciar outro dialogo LAN.";
            }
            String topic = req["topic"] | "como esta o dia hoje";
            topic.trim();
            if (topic.length() > 120) topic = topic.substring(0, 120);
            int maxTurns = constrain((int)(req["max_turns"] | MESH_MAX_DIALOG_TURNS), 1, MESH_MAX_DIALOG_TURNS);
            lastDialogMs = now;

            JsonDocument pkt;
            pkt["type"] = "DIALOG_TURN";
            if (msgId.length() > 0) pkt["msg_id"] = msgId;
            pkt["turn"] = 1;
            pkt["max_turns"] = maxTurns;
            pkt["topic"] = topic;
            sendUdpPacket(pkt, target);

            // Nao auto-dispara dialogo no proprio remetente quando ja existem colegas na rede
            if (isTargetForMe(target) && peers.empty()) {
                pendingDialog.active = true;
                pendingDialog.fromId = target;
                pendingDialog.fromName = nvs.getDeviceName();
                pendingDialog.topic = topic;
                pendingDialog.prevMsg = "";
                pendingDialog.turn = 1;
                pendingDialog.maxTurns = maxTurns;
            }
            return String("Dialogo Multi-Ciborgue iniciado (limite ") + String(maxTurns) + " turnos).";
        }

        if (action == "choreo") {
            String mode = req["mode"] | "wave_rgb";
            mode.toLowerCase();
            mode.trim();
            String rpsChoice = "";
            if (mode == "rps_game") {
                rpsChoice = rpsChoiceName(esp_random() % 3);
            }
            JsonDocument pkt;
            pkt["type"] = "CHOREO";
            if (msgId.length() > 0) pkt["msg_id"] = msgId;
            pkt["mode"] = mode;
            pkt["delay_ms"] = 180;
            if (rpsChoice.length() > 0) pkt["choice"] = rpsChoice;
            sendUdpPacket(pkt, target);
            if (isTargetForMe(target)) {
                executeChoreo(mode, nvs.getDeviceName(), "", false, rpsChoice);
            }
            return String("Coreografia '") + mode + "' executada.";
        }

        okOut = false;
        return "Acao Multi-Ciborgue desconhecida.";
    }

public:
    void update() {
        drainWork();
        if (!nvs.isWifiConnected()) {
            udpStarted = false;
            return;
        }
        ensureUdpStarted();

        if (udpStarted) {
            for (int i = 0; i < 4; ++i) {
                int pktSize = udp.parsePacket();
                if (pktSize <= 0) break;
                char buf[MaxDatagramBytes + 1];
                if (static_cast<size_t>(pktSize) > MaxDatagramBytes) {
                    udp.flush();
                    continue;
                }
                const int len = udp.read(buf, pktSize);
                if (len != pktSize) continue;
                JsonDocument doc;
                if (deserializeJson(doc, buf, len) || !doc.is<JsonObject>()) continue;
                const String sender = udp.remoteIP().toString();
                if ((doc["v"] | 1) != 2) {
                    handleIncomingPacket(doc.as<JsonObjectConst>(), sender, false);
                    continue;
                }
                const String payload = doc["payload"] | "";
                const String signature = doc["sig"] | "";
                if (!verifyPacket(payload, signature)) continue;

                JsonDocument packet;
                if (!deserializeJson(packet, payload) && packet.is<JsonObject>() &&
                    (packet["v"] | 0) == 2) {
                    handleIncomingPacket(packet.as<JsonObjectConst>(), sender, true);
                }
            }
        }

        unsigned long now = millis();
        if (now - lastHelloSentMs >= MESH_HELLO_INTERVAL_MS) {
            broadcastHello();
        }

        if (now - lastPeerPruneMs >= 2000UL) {
            lastPeerPruneMs = now;
            bool removed = false;
            for (auto it = peers.begin(); it != peers.end();) {
                if ((now - it->lastSeenMs) > MESH_PEER_TTL_MS) {
                    it = peers.erase(it);
                    removed = true;
                } else {
                    ++it;
                }
            }
            if (removed) publishPeers();
        }

        if (pendingDialog.active && !dialogTaskRunning) {
            PendingMeshDialog* ctx = new PendingMeshDialog(pendingDialog);
            pendingDialog.active = false;
            dialogTaskRunning = true;
            struct DialogArg {
                MeshManager* self;
                PendingMeshDialog* d;
            };
            DialogArg* arg = new DialogArg{this, ctx};
            auto entry = [](void* raw) {
                DialogArg* a = static_cast<DialogArg*>(raw);
                MeshManager* self = a->self;
                PendingMeshDialog d = *(a->d);
                delete a->d;
                delete a;
                self->runAsyncDialogTurn(d);
                self->dialogTaskRunning = false;
                vTaskDelete(nullptr);
            };
            if (xTaskCreatePinnedToCore(entry, "MeshDialogTask", 10240, arg, 1, nullptr, 1) != pdPASS) {
                delete ctx;
                delete arg;
                dialogTaskRunning = false;
            }
        }
    }

private:
    std::atomic<bool> dialogTaskRunning{false};

    void runAsyncDialogTurn(const PendingMeshDialog& d) {
        notifyUserActivity();
        String reply;
        if (dialogResponder) {
            reply = dialogResponder(d.fromName, d.topic, d.prevMsg, d.turn, d.maxTurns);
        } else {
            reply = String("Oi ") + d.fromName + "! Por aqui tudo tranquilo falando sobre " + d.topic + ".";
        }
        reply.replace("\n", " ");
        reply.trim();
        if (reply.length() > 160) reply = reply.substring(0, 160);

        if (reply.length() > 0) {
            String header = (d.fromName.length() > 0 && d.fromName != nvs.getDeviceName())
                                ? d.fromName
                                : String("Dialogo LAN");
            display.showIntercomWidget(header, reply, 9000UL);
            sfx.play(SFX_WAKE);
            speakOutLoud(reply);
            if (d.turn < d.maxTurns) {
                JsonDocument nextPkt;
                nextPkt["type"] = "DIALOG_TURN";
                nextPkt["turn"] = d.turn + 1;
                nextPkt["max_turns"] = d.maxTurns;
                nextPkt["topic"] = d.topic;
                nextPkt["message"] = reply;
                String nextTarget = (d.fromId.length() > 0 && d.fromId != nvs.getDeviceId()) ? d.fromId : String("*");
                if (!queueWork(WorkKind::Reply, nextPkt.as<JsonVariantConst>(), nextTarget)) {
                    serialWriteLine("EVT:LOG=[Mesh] Resposta de dialogo nao enfileirada.");
                }
            }
        }
    }
};

#endif // CIBORGUE_MESH_MANAGER_H
