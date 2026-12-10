#ifndef CIBORGUE_AI_JOB_QUEUE_H
#define CIBORGUE_AI_JOB_QUEUE_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include "config.h"
#include "serial_io.h"
#include "robot_types.h"
#include "display_hal.h"
#include "led_controller.h"
#include "memory_manager.h"
#include "gemini_brain.h"
#include "captive_portal.h"

extern void setRobotState(RobotState newState);
extern void speakOutLoud(const String& text);

enum AiJobStatus : uint8_t {
    AI_JOB_EMPTY = 0,
    AI_JOB_PENDING,
    AI_JOB_DONE,
    AI_JOB_ERROR
};

struct AiJobRecord {
    uint32_t id = 0;
    AiJobStatus status = AI_JOB_EMPTY;
    String source = "";
    String prompt = "";
    String reply = "";
    String error = "";
    RobotState finalState = STATE_IDLE;
    FaceEmotion finalEmotion = EMO_NEUTRAL;
    uint8_t ledR = 0, ledG = 0, ledB = 0;
    unsigned long createdAtMs = 0;
    unsigned long finishedAtMs = 0;
};

class AiJobQueue {
private:
    static constexpr size_t MAX_SLOTS = 4;

    GeminiBrain& brain;
    DisplayHAL& display;
    LedController& led;
    MemoryManager& memory;
    CaptivePortalManager& portal;
    volatile RobotState& currentState;
    FaceEmotion& currentEmotion;

    AiJobRecord slots[MAX_SLOTS];
    size_t nextSlotIdx = 0;
    uint32_t nextJobId = 1;
    SemaphoreHandle_t mux = nullptr;
    QueueHandle_t workQueue = nullptr;
    TaskHandle_t workerHandle = nullptr;

    static void workerEntry(void* arg) {
        static_cast<AiJobQueue*>(arg)->workerLoop();
    }

    int findSlotLocked(uint32_t id) const {
        if (id == 0) return -1;
        for (size_t i = 0; i < MAX_SLOTS; ++i) {
            if (slots[i].id == id && slots[i].status != AI_JOB_EMPTY) {
                return (int)i;
            }
        }
        return -1;
    }

    void workerLoop() {
        uint32_t jobId = 0;
        while (true) {
            if (xQueueReceive(workQueue, &jobId, portMAX_DELAY) != pdTRUE) {
                continue;
            }

            String prompt;
            String source;
            if (mux && xSemaphoreTake(mux, portMAX_DELAY) == pdTRUE) {
                int idx = findSlotLocked(jobId);
                if (idx >= 0) {
                    prompt = slots[idx].prompt;
                    source = slots[idx].source;
                }
                xSemaphoreGive(mux);
            }
            if (prompt.length() == 0) continue;

            if (display.isDeskClockActive()) {
                display.setDeskClock(false);
            }
            setRobotState(STATE_THINK);
            display.setSubtitle("Pensando...");

            unsigned long deadlineMs = millis() + AI_JOB_DEADLINE_MS;
            String reply = brain.ask(prompt, deadlineMs);
            reply.replace("\n", " ");
            reply.trim();

            if (!portal.isActive() && currentState == STATE_THINK) {
                setRobotState(STATE_IDLE);
            }
            if (reply.length() > 0) {
                display.setSubtitle(reply);
                speakOutLoud(reply);
            }
            requestTelemetryPacket();

            if (mux && xSemaphoreTake(mux, portMAX_DELAY) == pdTRUE) {
                int idx = findSlotLocked(jobId);
                if (idx >= 0) {
                    slots[idx].reply = reply;
                    slots[idx].status = (reply.length() > 0) ? AI_JOB_DONE : AI_JOB_ERROR;
                    slots[idx].error = (reply.length() > 0) ? "" : "Sem resposta do Gemini dentro do prazo.";
                    slots[idx].finalState = currentState;
                    slots[idx].finalEmotion = currentEmotion;
                    slots[idx].ledR = led.getR();
                    slots[idx].ledG = led.getG();
                    slots[idx].ledB = led.getB();
                    slots[idx].finishedAtMs = millis();
                }
                xSemaphoreGive(mux);
            }
        }
    }

public:
    AiJobQueue(GeminiBrain& b, DisplayHAL& d, LedController& l, MemoryManager& mem,
               CaptivePortalManager& cp, volatile RobotState& st, FaceEmotion& emo)
        : brain(b), display(d), led(l), memory(mem), portal(cp),
          currentState(st), currentEmotion(emo) {}

    void begin() {
        if (!mux) mux = xSemaphoreCreateMutex();
        if (!workQueue) workQueue = xQueueCreate(MAX_SLOTS, sizeof(uint32_t));
        if (mux && workQueue && !workerHandle) {
            xTaskCreatePinnedToCore(workerEntry, "AiWorkerTask", 10240, this, 2, &workerHandle, 1);
            serialWriteLine("EVT:LOG=[AI] Fila assincrona AiWorkerTask ativa (deadline=12s).");
        }
    }

    uint32_t enqueue(const String& prompt, const String& source) {
        if (!mux || !workQueue || prompt.length() == 0) return 0;
        uint32_t assignedId = 0;
        if (xSemaphoreTake(mux, pdMS_TO_TICKS(200)) == pdTRUE) {
            size_t slot = nextSlotIdx;
            nextSlotIdx = (nextSlotIdx + 1U) % MAX_SLOTS;
            assignedId = nextJobId++;
            if (nextJobId == 0) nextJobId = 1;
            slots[slot].id = assignedId;
            slots[slot].status = AI_JOB_PENDING;
            slots[slot].source = source;
            slots[slot].prompt = prompt;
            slots[slot].reply = "";
            slots[slot].error = "";
            slots[slot].createdAtMs = millis();
            slots[slot].finishedAtMs = 0;
            xSemaphoreGive(mux);
        }
        if (assignedId == 0) return 0;
        if (xQueueSend(workQueue, &assignedId, 0) != pdPASS) {
            if (xSemaphoreTake(mux, pdMS_TO_TICKS(100)) == pdTRUE) {
                int idx = findSlotLocked(assignedId);
                if (idx >= 0) {
                    slots[idx].status = AI_JOB_ERROR;
                    slots[idx].error = "Fila de IA cheia.";
                }
                xSemaphoreGive(mux);
            }
            return 0;
        }
        return assignedId;
    }

    bool buildResultJson(uint32_t id, String& outJson) {
        if (!mux || id == 0) return false;
        AiJobRecord snap;
        bool found = false;
        if (xSemaphoreTake(mux, pdMS_TO_TICKS(200)) == pdTRUE) {
            int idx = findSlotLocked(id);
            if (idx >= 0) {
                snap = slots[idx];
                found = true;
            }
            xSemaphoreGive(mux);
        }
        if (!found) return false;

        JsonDocument doc;
        doc["ok"] = (snap.status != AI_JOB_ERROR);
        doc["job_id"] = String(snap.id);
        if (snap.status == AI_JOB_PENDING) {
            doc["status"] = "pending";
        } else if (snap.status == AI_JOB_DONE) {
            doc["status"] = "done";
            doc["reply"] = snap.reply;
            memory.appendConversationProposal(doc, snap.reply);
            doc["state"] = stateToString(snap.finalState);
            doc["emotion"] = emotionToString(snap.finalEmotion);
            doc["led_r"] = snap.ledR;
            doc["led_g"] = snap.ledG;
            doc["led_b"] = snap.ledB;
        } else {
            doc["status"] = "error";
            doc["error"] = snap.error.length() > 0 ? snap.error : String("Erro ao processar pergunta.");
        }
        serializeJson(doc, outJson);
        return true;
    }
};

#endif // CIBORGUE_AI_JOB_QUEUE_H
