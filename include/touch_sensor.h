#ifndef CIBORGUE_TOUCH_SENSOR_H
#define CIBORGUE_TOUCH_SENSOR_H

#include <Arduino.h>
#include "config.h"
#include "robot_types.h"
#include "led_controller.h"
#include "display_hal.h"
#include "sfx_synth.h"
#include "personality_manager.h"

extern void notifyUserActivity();
extern bool isRobotSleeping();
extern void scheduleSleepyPetRestore(unsigned long holdMs);
extern void setRobotEmotion(FaceEmotion emotion);
extern bool handlePriorityTapAction();
extern void speakOutLoud(const String& text);

class TouchHeadSensor {
private:
    LedController& led;
    DisplayHAL& display;
    SfxSynth& sfx;
    PersonalityManager& personality;
    volatile RobotState& currentState;
    FaceEmotion& currentEmotion;

    float baseline = 0.0f;
    bool calibrated = false;
    int consecutiveHits = 0;
    unsigned long lastCheckMillis = 0;
    unsigned long lastPetReactionMillis = 0;
    int phraseIndex = 0;

    const char* PET_PHRASES[4] = {
        "Awn, que carinho gostoso nos meus circuitos!",
        "Hehehe, assim meu processador até esquenta de tanta felicidade!",
        "Adoro quando você faz carinho na minha cabeça!",
        "Carinho detectado! Meus níveis de alegria subiram para cem por cento!"
    };

public:
    TouchHeadSensor(LedController& l, DisplayHAL& d, SfxSynth& s, PersonalityManager& pm,
                    volatile RobotState& st, FaceEmotion& emo)
        : led(l), display(d), sfx(s), personality(pm), currentState(st), currentEmotion(emo) {}

    void begin() {
#if ENABLE_TOUCH_SENSOR
        // Aquecimento do Touch FSM v2 (22-bit) do ESP32-S3 + rejeicao de leituras saturadas no boot
        for (int w = 0; w < 6; w++) {
            (void)touchRead(PIN_TOUCH_HEAD);
            delay(12);
        }
        uint64_t sum = 0;
        int validSamples = 0;
        for (int i = 0; i < 16; i++) {
            uint32_t v = touchRead(PIN_TOUCH_HEAD);
            if (v > 100U && v < 2500000U) {
                sum += v;
                validSamples++;
            }
            delay(10);
        }
        baseline = (validSamples >= 4) ? (float)(sum / (uint64_t)validSamples) : 16000.0f;
        calibrated = true;
        serialPrintf("EVT:LOG=Sensor Touch de Carinho (GPIO %d) calibrado (baseline=%.0f)\n",
                     PIN_TOUCH_HEAD, baseline);
#endif
    }

    void triggerPetReaction(bool shouldSpeak = true, bool fromPhysicalTouch = false) {
        const bool wasSleeping = isRobotSleeping();
        if (!wasSleeping) {
            notifyUserActivity();
        }
        if (fromPhysicalTouch && handlePriorityTapAction()) {
            lastPetReactionMillis = millis();
            return;
        }
        lastPetReactionMillis = millis();
        FaceEmotion emo = personality.onPet();
        setRobotEmotion(emo);
        if (!wasSleeping) {
            if (emo == EMO_SHAME) {
                led.setCustomColor(255, 110, 170, LED_MODE_PULSE);
            } else {
                led.setCustomColor(255, 50, 150, LED_MODE_PULSE);
            }
        } else {
            // Reacao fofa sonolenta: mantem brilho suave e volta a SLEEPY apos 6s
            scheduleSleepyPetRestore(6000UL);
        }
        const float gain = wasSleeping ? 0.35f : personality.reactionGain(true);
        if (emo == EMO_SHAME) {
            sfx.play(SFX_SHAME, gain);
        } else {
            sfx.play(emo == EMO_HAPPY ? SFX_HAPPY : SFX_LOVE, gain);
        }

        serialWriteLine("EVT:PET=1");

        if (shouldSpeak && currentState != STATE_SPEAK && currentState != STATE_THINK && currentState != STATE_LISTEN) {
            const char* phrase = wasSleeping
                ? "Hmm... que carinho gostoso, vou continuar tirando meu cochilo..."
                : ((emo == EMO_SHAME)
                    ? "Ai... assim eu fico até sem graça com tanto carinho!"
                    : PET_PHRASES[phraseIndex % 4]);
            phraseIndex++;
            ::speakOutLoud(phrase);
        }
    }

    void resetAfterWake() {
        consecutiveHits = 0;
        lastCheckMillis = millis();
    }

    void update() {
#if ENABLE_TOUCH_SENSOR
        if (!calibrated) return;
        unsigned long now = millis();
        if (now - lastCheckMillis < 40) return; // Amostragem a 25 Hz
        lastCheckMillis = now;

        // Evita disparo dentro do cooldown curto, mas permite toque prioritário durante alarme/widget/desk-clock
        bool canInterrupt = handlePriorityTapActionCheckOnly();
        if (!canInterrupt) {
            if (currentState == STATE_SPEAK || currentState == STATE_THINK || currentState == STATE_LISTEN) return;
            if (now - lastPetReactionMillis < 6000) return;
        } else if (now - lastPetReactionMillis < 900) {
            return;
        }

        float val = (float)touchRead(PIN_TOUCH_HEAD);
        if (val <= 100.0f) return;

        // No ESP32-S3 (22-bit, teto 4.194.303), o valor sobe ao tocar; nunca deixar threshold > 3.900.000
        float deltaReq = max(2200.0f, baseline * 0.22f);
        float threshold = min(3900000.0f, baseline + deltaReq);
        if (val > threshold) {
            consecutiveHits++;
            if (consecutiveHits >= 3) { // 120ms de toque contínuo confirmado
                consecutiveHits = 0;
                serialPrintf("EVT:LOG=Toque físico detectado no GPIO %d (leitura=%.0f, base=%.0f)\n",
                             PIN_TOUCH_HEAD, val, baseline);
                triggerPetReaction(true, true);
            }
        } else {
            consecutiveHits = 0;
            // Se soltou o dedo apos boot/saturacao, desce baseline rapido; so sobe devagar longe de toque
            if (val < baseline) {
                baseline = 0.80f * baseline + 0.20f * val;
            } else if (val < baseline + deltaReq * 0.35f) {
                baseline = 0.997f * baseline + 0.003f * val;
            }
        }
#endif
    }

    bool handlePriorityTapActionCheckOnly() const {
        return display.isDeskClockActive() || display.hasActiveCard() || (currentState == STATE_ALERT);
    }
};

#endif // CIBORGUE_TOUCH_SENSOR_H
