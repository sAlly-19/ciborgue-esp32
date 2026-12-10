#ifndef CIBORGUE_ALARM_MANAGER_H
#define CIBORGUE_ALARM_MANAGER_H

#include <Arduino.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <vector>
#include <algorithm>
#include <limits.h>
#include "state_storage.h"
#include <time.h>
#include "config.h"
#include "robot_types.h"
#include "led_controller.h"
#include "display_hal.h"
#include "sfx_synth.h"

extern void setRobotState(RobotState newState);
extern void setRobotEmotion(FaceEmotion newEmotion);
extern void notifyUserActivity();
extern void sendTelemetryPacket();
extern void speakOutLoud(const String& text);

/**
 * Gerencia até 6 despertadores recorrentes persistidos na Flash NVS ("cib_alm") com disparo NTP.
 */
class AlarmManager {
private:
    SemaphoreHandle_t stateMutex = nullptr;
    LedController& led;
    DisplayHAL& display;
    SfxSynth& sfx;
    volatile RobotState& currentState;
    FaceEmotion& currentEmotion;

    std::vector<AlarmItem> alarms;
    bool alarmsLoaded = false;
    uint32_t nextId = 1;
    bool ringing = false;
    unsigned long ringingStartMs = 0;
    unsigned long lastRingSfxMs = 0;
    unsigned long lastCheckMs = 0;
    long lastTriggeredKey = -1;

    static String formatHHMM(uint8_t h, uint8_t m) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)h, (unsigned)m);
        return String(buf);
    }

    static String maskToPt(uint8_t mask) {
        if (mask == 0)    return "único";
        if (mask == 0x7F) return "todos os dias";
        if (mask == 0x3E) return "seg a sex";
        if (mask == 0x41) return "fim de semana";
        return "recorrente";
    }

    void syncDisplayHint() const {
        display.setNextAlarmHint(getNextAlarmHint());
    }

    bool publishAlarms(std::vector<AlarmItem>& updated, uint32_t updatedNextId) {
        if (!alarmsLoaded) return false;
        JsonDocument doc;
        doc["next_id"] = updatedNextId;
        auto items = doc["items"].to<JsonArray>();
        for (const auto& alarm : updated) {
            JsonObject item = items.add<JsonObject>();
            item["id"] = alarm.id;
            item["h"] = alarm.hour;
            item["m"] = alarm.minute;
            item["mask"] = alarm.daysMask;
            item["en"] = alarm.enabled;
            item["lbl"] = alarm.label;
        }
        if (!storeStateJson("cib_alm", "alarms", doc)) return false;
        alarms.swap(updated);
        nextId = updatedNextId;
        syncDisplayHint();
        emitAlarmsPacket();
        return true;
    }

public:
    AlarmManager(LedController& l, DisplayHAL& d, SfxSynth& s,
                 volatile RobotState& st, FaceEmotion& emo)
        : led(l), display(d), sfx(s), currentState(st), currentEmotion(emo) {}

    void begin() {
        if (!stateMutex) stateMutex = xSemaphoreCreateRecursiveMutex();
        StateStorageGuard lock(stateMutex);
        if (!lock) return;
        String raw = "[]";
        Preferences prefs;
        if (prefs.begin("cib_alm", true)) {
            raw = prefs.getString("alarms", "[]");
            nextId = max(uint32_t(1), uint32_t(prefs.getUChar("next_id", 1)));
            prefs.end();
        }

        alarms.clear();
        JsonDocument doc;
        if (deserializeJson(doc, raw)) return;
        const bool currentFormat = doc.is<JsonObject>();
        const JsonArrayConst savedAlarms = currentFormat ? doc["items"].as<JsonArrayConst>()
                                                        : doc.as<JsonArrayConst>();
        if (savedAlarms.isNull()) return;
        alarmsLoaded = true;
        if (currentFormat) nextId = max(uint32_t(1), doc["next_id"] | uint32_t(1));
        for (JsonObjectConst saved : savedAlarms) {
            const uint32_t id = saved["id"] | uint32_t(0);
            if (id && id < INT_MAX) nextId = max(nextId, id + 1);
        }
        for (JsonObjectConst saved : savedAlarms) {
            if (alarms.size() >= ALARM_MAX_SLOTS) break;
            AlarmItem item;
            item.id = saved["id"] | uint32_t(0);
            item.hour = constrain(saved["h"] | 7, 0, 23);
            item.minute = constrain(saved["m"] | 0, 0, 59);
            item.daysMask = saved["mask"] | 0x7F;
            item.enabled = saved["en"] | true;
            item.label = saved["lbl"] | "Alarme";
            bool duplicate = false;
            for (const auto& alarm : alarms) duplicate |= alarm.id == item.id;
            if (!item.id || item.id >= INT_MAX || duplicate) {
                if (nextId >= INT_MAX) continue;
                item.id = nextId++;
            }
            alarms.push_back(std::move(item));
        }
        syncDisplayHint();
    }

    bool isRinging() const {
        StateStorageGuard lock(stateMutex);
        return lock && ringing;
    }

    int getTotalCount() const {
        StateStorageGuard lock(stateMutex);
        return lock ? alarms.size() : 0;
    }

    String getNextAlarmHint() const {
        StateStorageGuard lock(stateMutex);
        if (!lock) return "";
        for (const auto& alarm : alarms) {
            if (alarm.enabled) return formatHHMM(alarm.hour, alarm.minute);
        }
        return "";
    }

    String addAlarm(int hour, int minute, uint8_t daysMask, const String& label, bool* ok = nullptr) {
        if (ok) *ok = false;
        StateStorageGuard lock(stateMutex);
        if (!lock) return "Agenda indisponivel.";
        if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
            return "Horario invalido para o alarme.";
        }
        if (alarms.size() >= ALARM_MAX_SLOTS || nextId >= INT_MAX) {
            return "Limite de alarmes atingido.";
        }

        AlarmItem item;
        item.id = nextId;
        item.hour = hour;
        item.minute = minute;
        item.daysMask = daysMask;
        item.enabled = true;
        item.label = label;
        item.label.trim();
        if (item.label.isEmpty()) item.label = "Despertador";
        auto updated = alarms;
        updated.push_back(item);
        if (!publishAlarms(updated, nextId + 1)) return "Falha ao gravar alarme na Flash NVS.";

        if (ok) *ok = true;
        sfx.play(SFX_WAKE);
        sendTelemetryPacket();
        return String("Alarme #") + String(item.id) + " salvo para " +
               formatHHMM(item.hour, item.minute) + " (" + maskToPt(daysMask) + "): " + item.label + ".";
    }

    String removeAlarm(int id, bool* ok = nullptr) {
        if (ok) *ok = false;
        StateStorageGuard lock(stateMutex);
        if (!lock) return "Agenda indisponivel.";
        auto updated = alarms;
        const auto found = std::find_if(updated.begin(), updated.end(), [id](const AlarmItem& alarm) {
            return id > 0 && alarm.id == static_cast<uint32_t>(id);
        });
        if (found == updated.end()) return "Alarme nao encontrado; informe um ID valido.";
        const String hour = formatHHMM(found->hour, found->minute);
        updated.erase(found);
        if (!publishAlarms(updated, nextId)) return "Falha ao remover alarme na Flash NVS.";
        if (ok) *ok = true;
        sendTelemetryPacket();
        return "Alarme das " + hour + " removido.";
    }

    String toggleAlarm(int id, bool enabled, bool* ok = nullptr) {
        if (ok) *ok = false;
        StateStorageGuard lock(stateMutex);
        if (!lock) return "Agenda indisponivel.";
        auto updated = alarms;
        for (auto& alarm : updated) {
            if (id <= 0 || alarm.id != static_cast<uint32_t>(id)) continue;
            alarm.enabled = enabled;
            if (!publishAlarms(updated, nextId)) return "Falha ao atualizar alarme na Flash NVS.";
            if (ok) *ok = true;
            sendTelemetryPacket();
            return String("Alarme #") + String(id) + (enabled ? " ativado." : " desativado.");
        }
        return "Alarme nao encontrado; informe um ID valido.";
    }

    String clearAlarms(bool* ok = nullptr) {
        if (ok) *ok = false;
        StateStorageGuard lock(stateMutex);
        if (!lock) return "Agenda indisponivel.";
        std::vector<AlarmItem> updated;
        if (!publishAlarms(updated, nextId)) return "Falha ao limpar alarmes na Flash NVS.";
        if (ringing) stopRinging();
        if (ok) *ok = true;
        sendTelemetryPacket();
        return "Alarmes apagados da Flash NVS.";
    }

    String listAlarmsSummary() const {
        StateStorageGuard lock(stateMutex);
        if (!lock) return "";
        if (alarms.empty()) {
            return "Você não tem nenhum alarme salvo na NVS.";
        }
        String res = String("Alarmes configurados (") + String(alarms.size()) + "): ";
        for (size_t i = 0; i < alarms.size(); i++) {
            const auto& a = alarms[i];
            if (i > 0) res += "; ";
            res += String("#") + String(a.id) + " às " + formatHHMM(a.hour, a.minute) +
                   " (" + (a.enabled ? "ativo" : "pausado") + " - " + a.label + ")";
        }
        res += ".";
        return res;
    }

    String getAlarmsJson() const {
        StateStorageGuard lock(stateMutex);
        if (!lock) return "[]";
        JsonDocument doc;
        JsonArray arr = doc.to<JsonArray>();
        for (const auto& a : alarms) {
            JsonObject o = arr.add<JsonObject>();
            o["id"]       = a.id;
            o["hour"]     = a.hour;
            o["minute"]   = a.minute;
            o["time"]     = formatHHMM(a.hour, a.minute);
            o["daysMask"] = a.daysMask;
            o["enabled"]  = a.enabled;
            o["label"]    = a.label;
        }
        String out;
        serializeJson(doc, out);
        return out;
    }

    void emitAlarmsPacket() const {
        Serial.printf("EVT:ALARMS=%s\n", getAlarmsJson().c_str());
    }

    void stopRinging() {
        StateStorageGuard lock(stateMutex);
        if (!lock) return;
        if (!ringing) return;
        ringing = false;
        display.clearAlarmRingWidget();
        Serial.println("EVT:WIDGET={\"type\":\"NONE\"}");
        if (currentState == STATE_ALERT) {
            setRobotState(STATE_IDLE);
        }
        setRobotEmotion(EMO_NEUTRAL);
        led.setStateMode();
        emitAlarmsPacket();
        sendTelemetryPacket();
        Serial.println("EVT:LOG=Alarme silenciado.");
    }

    void update() {
        StateStorageGuard lock(stateMutex);
        if (!lock) return;
        unsigned long now = millis();

        if (ringing) {
            if ((now - lastRingSfxMs) >= ALARM_RING_REPEAT_MS) {
                lastRingSfxMs = now;
                sfx.play(SFX_ALERT);
            }
            if ((now - ringingStartMs) >= ALARM_AUTO_STOP_MS) {
                stopRinging();
            }
        }

        if (alarms.empty() || (now - lastCheckMs) < 1000UL) return;
        lastCheckMs = now;

        struct tm ti;
        if (!getLocalTime(&ti, 0) || ti.tm_year < 100) return;

        long curKey = ((long)ti.tm_year * 366L + ti.tm_yday) * 1440L + ti.tm_hour * 60L + ti.tm_min;
        if (curKey == lastTriggeredKey) return;

        bool modified = false;
        JsonDocument event;
        JsonArray occurrences = event["occurrences"].to<JsonArray>();
        String labels;
        uint32_t firstId = 0;
        auto updated = alarms;
        for (auto& alarm : updated) {
            if (!alarm.enabled || alarm.hour != ti.tm_hour || alarm.minute != ti.tm_min) continue;
            if (alarm.daysMask != 0 && !(alarm.daysMask & (1 << ti.tm_wday))) continue;

            if (occurrences.size() == 0) firstId = alarm.id;
            auto occurrence = occurrences.add<JsonObject>();
            occurrence["id"] = alarm.id;
            occurrence["label"] = alarm.label;
            if (labels.length() > 0) labels += ", ";
            labels += alarm.label;

            if (alarm.daysMask == 0) {
                alarm.enabled = false;
                modified = true;
            }
        }

        if (occurrences.size() > 0) {
            if (event.overflowed() || (modified && !publishAlarms(updated, nextId))) return;
            lastTriggeredKey = curKey;
            const String hhmm = formatHHMM(ti.tm_hour, ti.tm_min);
            const bool firstAlert = !ringing;
            if (firstAlert) {
                ringing = true;
                ringingStartMs = now;
                lastRingSfxMs = now;
                sfx.play(SFX_ALERT);
                speakOutLoud(String("Atencao! Alarme das ") + hhmm + ": " + labels + "!");
            }
            notifyUserActivity();
            setRobotState(STATE_ALERT);
            setRobotEmotion(EMO_SURPRISED);
            display.showAlarmRingWidget(hhmm, labels);

            event["type"] = "ALARM_RING";
            event["id"] = firstId;
            event["time"] = hhmm;
            event["label"] = labels;
            String out;
            serializeJson(event, out);
            Serial.printf("EVT:WIDGET=%s\n", out.c_str());
            sendTelemetryPacket();
        }

    }
};

#endif // CIBORGUE_ALARM_MANAGER_H
