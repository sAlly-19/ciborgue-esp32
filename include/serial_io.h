#ifndef CIBORGUE_SERIAL_IO_H
#define CIBORGUE_SERIAL_IO_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <stdarg.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

static SemaphoreHandle_t gSerialMux = nullptr;
static SemaphoreHandle_t gTlsNetMux = nullptr;
static std::atomic<bool> gTelemetryPending{false};

#ifndef CIBORGUE_PSRAM_JSON_ALLOCATOR_DEFINED
#define CIBORGUE_PSRAM_JSON_ALLOCATOR_DEFINED
struct PsramJsonAllocator : ArduinoJson::Allocator {
    void* allocate(size_t size) override {
        void* p = ps_malloc(size);
        return p ? p : malloc(size);
    }
    void deallocate(void* ptr) override {
        free(ptr);
    }
    void* reallocate(void* ptr, size_t new_size) override {
        void* p = ps_realloc(ptr, new_size);
        return p ? p : realloc(ptr, new_size);
    }
};
#endif

inline void serialIoInit() {
    if (!gSerialMux) {
        gSerialMux = xSemaphoreCreateRecursiveMutex();
    }
    if (!gTlsNetMux) {
        gTlsNetMux = xSemaphoreCreateMutex();
    }
}

class TlsNetGuard {
private:
    bool locked = false;
public:
    explicit TlsNetGuard(TickType_t waitTicks = pdMS_TO_TICKS(15000)) {
        if (gTlsNetMux && xSemaphoreTake(gTlsNetMux, waitTicks) == pdTRUE) {
            locked = true;
        }
    }
    ~TlsNetGuard() {
        if (locked && gTlsNetMux) {
            xSemaphoreGive(gTlsNetMux);
        }
    }
    bool acquired() const { return locked || (gTlsNetMux == nullptr); }
};

class SerialGuard {
private:
    bool locked = false;
public:
    explicit SerialGuard(TickType_t waitTicks = pdMS_TO_TICKS(250)) {
        if (gSerialMux && xSemaphoreTakeRecursive(gSerialMux, waitTicks) == pdTRUE) {
            locked = true;
        }
    }
    ~SerialGuard() {
        if (locked && gSerialMux) {
            xSemaphoreGiveRecursive(gSerialMux);
        }
    }
};

inline void serialWriteLine(const char* line) {
    if (!line) return;
    SerialGuard guard;
    Serial.println(line);
}

inline void serialWriteLine(const String& line) {
    SerialGuard guard;
    Serial.println(line);
}

inline void serialPrintf(const char* fmt, ...) {
    if (!fmt) return;
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    SerialGuard guard;
    Serial.print(buf);
}

inline void requestTelemetryPacket() {
    gTelemetryPending.store(true);
}

#endif // CIBORGUE_SERIAL_IO_H
