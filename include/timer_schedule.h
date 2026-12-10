#pragma once

#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "millis_deadline.h"
#include "robot_types.h"

class TimerSchedule {
public:
    void begin() { if (!mutex) mutex = xSemaphoreCreateMutex(); }

    uint32_t start(uint32_t now, int seconds, const String& label) {
        if (!lock()) return 0;
        uint32_t id = 0;
        for (auto& timer : timers) {
            if (timer.active) continue;
            do {
                ++lastId;
            } while (!lastId || findId(lastId) != Capacity);
            timer.active = true;
            timer.id = id = lastId;
            timer.durationSec = seconds;
            timer.targetMillis = now + uint32_t(seconds) * 1000U;
            timer.label = label;
            break;
        }
        xSemaphoreGive(mutex);
        return id;
    }

    RobotTimer next(uint32_t now) const {
        if (!lock()) return RobotTimer{};
        const size_t slot = findNext(now);
        RobotTimer result = slot < Capacity ? timers[slot] : RobotTimer{};
        xSemaphoreGive(mutex);
        return result;
    }

    bool cancel(uint32_t now, uint32_t id = 0) {
        if (!lock()) return false;
        const size_t slot = id ? findId(id) : findNext(now);
        if (slot < Capacity) timers[slot] = RobotTimer{};
        xSemaphoreGive(mutex);
        return slot < Capacity;
    }

    RobotTimer takeDue(uint32_t now) {
        if (!lock()) return RobotTimer{};
        const size_t slot = findNext(now);
        RobotTimer result;
        if (slot < Capacity && millisDeadlineReached(now, timers[slot].targetMillis)) {
            result = timers[slot];
            timers[slot] = RobotTimer{};
        }
        xSemaphoreGive(mutex);
        return result;
    }

    void writeList(JsonArray list, uint32_t now) const {
        if (!lock()) return;
        for (const auto& timer : timers) {
            if (!timer.active) continue;
            auto entry = list.add<JsonObject>();
            entry["id"] = timer.id;
            entry["label"] = timer.label;
            entry["total_s"] = timer.durationSec;
            entry["remaining_s"] = remainingMs(now, timer) / 1000U;
        }
        xSemaphoreGive(mutex);
    }

private:
    static constexpr size_t Capacity = 8;
    RobotTimer timers[Capacity]{};
    uint32_t lastId = 0;
    SemaphoreHandle_t mutex = nullptr;

    bool lock() const { return mutex && xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE; }

    static uint32_t remainingMs(uint32_t now, const RobotTimer& timer) {
        return millisDeadlineReached(now, timer.targetMillis) ? 0U : uint32_t(timer.targetMillis - now);
    }

    size_t findId(uint32_t id) const {
        for (size_t slot = 0; slot < Capacity; ++slot) {
            if (timers[slot].active && timers[slot].id == id) return slot;
        }
        return Capacity;
    }

    size_t findNext(uint32_t now) const {
        size_t best = Capacity;
        for (size_t slot = 0; slot < Capacity; ++slot) {
            if (!timers[slot].active) continue;
            if (best == Capacity || remainingMs(now, timers[slot]) < remainingMs(now, timers[best])) {
                best = slot;
            }
        }
        return best;
    }
};
