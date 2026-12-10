#pragma once

#include <ArduinoJson.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

class StateStorageGuard {
public:
    explicit StateStorageGuard(SemaphoreHandle_t mutex)
        : acquired(mutex && xSemaphoreTakeRecursive(mutex, portMAX_DELAY) == pdTRUE ? mutex : nullptr) {}

    ~StateStorageGuard() { if (acquired) xSemaphoreGiveRecursive(acquired); }
    StateStorageGuard(const StateStorageGuard&) = delete;
    StateStorageGuard& operator=(const StateStorageGuard&) = delete;
    explicit operator bool() const { return acquired != nullptr; }

private:
    SemaphoreHandle_t acquired;
};

inline bool storeStateJson(const char* nameSpace, const char* key, const JsonDocument& data) {
    if (data.overflowed()) return false;
    String text;
    const size_t expected = measureJson(data);
    if (!expected || !text.reserve(expected) || serializeJson(data, text) != expected) return false;
    Preferences prefs;
    if (!prefs.begin(nameSpace, false)) return false;
    const bool saved = prefs.putString(key, text) == text.length();
    prefs.end();
    return saved;
}
