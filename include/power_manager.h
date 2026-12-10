#ifndef CIBORGUE_POWER_MANAGER_H
#define CIBORGUE_POWER_MANAGER_H

#include <Arduino.h>
#include <WiFi.h>
#include <esp_bt.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <driver/touch_sensor.h>
#include "config.h"
#include "robot_types.h"
#include "nvs_config.h"
#include "led_controller.h"
#include "display_hal.h"
#include "sfx_synth.h"
#include "touch_sensor.h"
#include "pomodoro_manager.h"
#include "captive_portal.h"
#include "personality_manager.h"
#include "alarm_manager.h"

extern volatile bool animPaused;
extern volatile bool animIsParked;
extern void setRobotState(RobotState newState);
extern void triggerPhysicalVoiceListen();
extern void setRobotEmotion(FaceEmotion newEmotion);
extern void sendTelemetryPacket();
extern void setDeskClockMode(bool active);

class PowerManager {
private:
    NvsConfigManager& nvs;
    LedController& led;
    DisplayHAL& display;
    SfxSynth& sfx;
    TouchHeadSensor& touchSensor;
    PomodoroManager& pomodoro;
    CaptivePortalManager& portal;
    PersonalityManager& personality;
    AlarmManager& alarms;

    PowerStage stage = PWR_AWAKE;
    unsigned long lastActivityMillis = 0;
    bool sleepRequestedNow = false;
    unsigned long sleepyReactionRestoreAtMs = 0;

    // Debounce e detecção de clique curto / pressão longa do botão BOOT (GPIO 0)
    int lastRawBtn = HIGH;
    int stableBtn = HIGH;
    unsigned long lastDebounceAt = 0;
    unsigned long btnPressedAt = 0;
    bool holdTriggered = false;

    void handleBootButton(volatile RobotState& currentState) {
        int raw = digitalRead(PIN_BOOT_BUTTON);
        unsigned long now = millis();
        if (raw != lastRawBtn) {
            lastDebounceAt = now;
            lastRawBtn = raw;
        }
        if ((now - lastDebounceAt) < 40UL) return;

        if (raw != stableBtn) {
            stableBtn = raw;
            if (stableBtn == LOW) {
                btnPressedAt = now;
                holdTriggered = false;
            } else {
                // Botão solto
                if (!holdTriggered) {
                    unsigned long dur = now - btnPressedAt;
                    if (dur < 1000UL) {
                        if (alarms.isRinging()) {
                            registerActivity();
                            alarms.stopRinging();
                        } else if (display.isDeskClockActive()) {
                            registerActivity();
                            setDeskClockMode(false);
                        } else if (stage == PWR_ECO_SLEEPY || stage == PWR_LIGHT_SLEEP) {
                            registerActivity();
                            sfx.play(SFX_WAKE);
                        } else if (currentState == STATE_ALERT) {
                            registerActivity();
                            setRobotState(STATE_IDLE);
                            setRobotEmotion(EMO_NEUTRAL);
                        } else {
                            registerActivity();
#if ENABLE_PHYSICAL_AUDIO
                            triggerPhysicalVoiceListen();
                            Serial.println("EVT:LOG=Botão BOOT: iniciando escuta de voz no microfone INMP441...");
#else
                            bool nextMute = !nvs.isSfxMuted();
                            nvs.saveSfxMuted(nextMute);
                            if (!nextMute) {
                                sfx.play(SFX_WINK);
                            }
                            Serial.printf("EVT:LOG=Botão BOOT: áudio %s.\n", nextMute ? "mutado" : "reativado");
                            sendTelemetryPacket();
#endif
                        }
                    }
                }
            }
        } else if (stableBtn == LOW && !holdTriggered) {
            if ((now - btnPressedAt) >= BOOT_PORTAL_HOLD_MS) {
                holdTriggered = true;
                Serial.println("EVT:LOG=Botão BOOT pressionado por 3s -> Abrindo Portal Cativo Wi-Fi...");
                portal.startPortal(true);
            }
        }
    }

public:
    PowerManager(NvsConfigManager& n, LedController& l, DisplayHAL& d, SfxSynth& s,
                 TouchHeadSensor& t, PomodoroManager& p, CaptivePortalManager& cp,
                 PersonalityManager& pm, AlarmManager& am)
        : nvs(n), led(l), display(d), sfx(s), touchSensor(t), pomodoro(p), portal(cp),
          personality(pm), alarms(am) {}

    void begin() {
        pinMode(PIN_BOOT_BUTTON, INPUT_PULLUP);
        lastActivityMillis = millis();
    }

    PowerStage getStage() const { return stage; }
    bool isSleepingOrPending() const { return sleepRequestedNow || stage != PWR_AWAKE; }

    void scheduleSleepyFaceRestore(unsigned long holdMs = 5000UL) {
        if (stage == PWR_LIGHT_SLEEP || stage == PWR_ECO_SLEEPY) {
            sleepyReactionRestoreAtMs = millis() + holdMs;
        }
    }

    void setDisplayBrightness(uint8_t level) {
        nvs.saveTftBrightness(level);
        if (stage == PWR_AWAKE) display.setBrightness(level);
        else if (stage == PWR_ECO_SLEEPY) display.setBrightness(min(uint8_t{35}, level));
        else if (stage == PWR_LIGHT_SLEEP) display.setBrightness(min(uint8_t{20}, level));
    }

    void registerActivity() {
        lastActivityMillis = millis();
        sleepyReactionRestoreAtMs = 0;
        if (stage == PWR_ECO_SLEEPY || stage == PWR_LIGHT_SLEEP) {
            stage = PWR_AWAKE;
            display.setBrightness(nvs.getTftBrightness());
            led.setBrightnessScale(1.0f);
            const bool btActive = (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) || nvs.isBleEnabled();
            WiFi.setSleep(btActive ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
            setRobotEmotion(EMO_NEUTRAL);
            personality.onRested();
            serialWriteLine("EVT:SLEEP=AWAKE");
            serialWriteLine("EVT:LOG=Acordou do Modo Sono (atividade detectada).");
            requestTelemetryPacket();
        }
    }

    void enterEcoMode() {
        if (stage != PWR_AWAKE) return;
        stage = PWR_ECO_SLEEPY;
        setRobotState(STATE_IDLE);
        setRobotEmotion(EMO_SLEEPY);
        display.setSubtitle("Modo Eco (Sonolento)...");
        display.setBrightness(min(uint8_t{35}, nvs.getTftBrightness()));
        led.setBrightnessScale(0.22f);
        Serial.println("EVT:SLEEP=ECO");
        Serial.println("EVT:LOG=Estágio 1 do Sono: Modo Eco / Sonolento ativado (Wi-Fi mantido online).");
        sendTelemetryPacket();
    }

    void requestLightSleep() {
        sleepRequestedNow = true;
    }

    void enterLightSleep(volatile RobotState& currentState) {
        if (portal.isActive() || display.isDeskClockActive() || alarms.isRinging()) {
            Serial.println("EVT:LOG=Modo Sono ignorado porque Portal, Desk Clock ou Alarme está ativo.");
            return;
        }

        // Sono Conectado: nunca desconecta Wi-Fi nem pausa o microfone/Edge Impulse ("Ciborgue")
        stage = PWR_LIGHT_SLEEP;
        animPaused = false;
        setRobotState(STATE_IDLE);
        setRobotEmotion(EMO_SLEEPY);
        display.setSubtitle("Dormindo... diga Ciborgue");
        display.setBrightness(min(uint8_t{20}, nvs.getTftBrightness()));
        led.setBrightnessScale(0.0f);
        led.turnOff();
        sfx.play(SFX_SLEEP);

        Serial.println("EVT:SLEEP=LIGHT");
        Serial.println("EVT:LOG=Modo Sono Conectado ativo (face SLEEPY, brilho=20, LED apagado, Wi-Fi e 'Ciborgue' online).");
        sendTelemetryPacket();
    }

    void update(volatile RobotState& currentState, const RobotTimer& activeTimer) {
        handleBootButton(currentState);

        if (sleepRequestedNow) {
            // Aguarda terminar eventual despedida ("Boa noite") antes de fixar o sono conectado
            if (currentState == STATE_SPEAK || currentState == STATE_THINK) {
                return;
            }
            sleepRequestedNow = false;
            enterLightSleep(currentState);
            return;
        }

        if (sleepyReactionRestoreAtMs != 0 && (long)(millis() - sleepyReactionRestoreAtMs) >= 0) {
            sleepyReactionRestoreAtMs = 0;
            if (stage == PWR_LIGHT_SLEEP || stage == PWR_ECO_SLEEPY) {
                setRobotState(STATE_IDLE);
                setRobotEmotion(EMO_SLEEPY);
                if (stage == PWR_LIGHT_SLEEP) {
                    display.setSubtitle("Dormindo... diga Ciborgue");
                    display.setBrightness(min(uint8_t{20}, nvs.getTftBrightness()));
                    led.setBrightnessScale(0.0f);
                    led.turnOff();
                }
            }
        }

        // Nunca dorme durante atividades ativas, Desk Clock, Alarme tocando ou Portal Cativo
        if (pomodoro.isActive() || activeTimer.active || portal.isActive() ||
            display.isDeskClockActive() || alarms.isRinging() ||
            (currentState != STATE_IDLE && currentState != STATE_CUSTOM)) {
            lastActivityMillis = millis();
            return;
        }

        unsigned long elapsed = millis() - lastActivityMillis;
        if (stage == PWR_AWAKE && elapsed >= SLEEP_ECO_TIMEOUT_MS) {
            enterEcoMode();
        } else if (stage == PWR_ECO_SLEEPY && elapsed >= SLEEP_LIGHT_TIMEOUT_MS) {
            enterLightSleep(currentState);
        }
    }
};

#endif // CIBORGUE_POWER_MANAGER_H
