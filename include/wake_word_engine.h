#ifndef CIBORGUE_WAKE_WORD_ENGINE_H
#define CIBORGUE_WAKE_WORD_ENGINE_H

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>
#include "edge-impulse-sdk/classifier/ei_run_classifier.h"

class WakeWordEngine {
private:
    static const int16_t* activeSlicePtr;
    int16_t* sliceBuf = nullptr;
    int ciborgueIdx = 0;
    bool ready = false;

    static int getSliceDataCallback(size_t offset, size_t length, float* out_ptr) {
        if (!activeSlicePtr || !out_ptr) return -1;
        return numpy::int16_to_float(activeSlicePtr + offset, out_ptr, length);
    }

public:
    static constexpr size_t SLICE_SAMPLES = EI_CLASSIFIER_SLICE_SIZE;

    bool begin() {
        if (ready) return true;
        sliceBuf = static_cast<int16_t*>(
            heap_caps_malloc(SLICE_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
        );
        if (!sliceBuf) {
            sliceBuf = static_cast<int16_t*>(malloc(SLICE_SAMPLES * sizeof(int16_t)));
        }
        if (!sliceBuf) return false;

        ciborgueIdx = 0;
        for (size_t i = 0; i < EI_CLASSIFIER_LABEL_COUNT; ++i) {
            if (strcmp(ei_classifier_inferencing_categories[i], "ciborgue") == 0) {
                ciborgueIdx = (int)i;
                break;
            }
        }
        run_classifier_init();
        ready = true;
        return true;
    }

    bool isReady() const { return ready; }

    void reset() {
        if (!ready) return;
        run_classifier_init();
    }

    int16_t* getSliceBuffer() { return sliceBuf; }

    bool runSlice(const int16_t* samples, float& outCiborgueScore, int& outInferenceMs) {
        if (!ready || !samples) return false;
        activeSlicePtr = samples;
        signal_t signal;
        signal.total_length = SLICE_SAMPLES;
        signal.get_data = &WakeWordEngine::getSliceDataCallback;

        ei_impulse_result_t result = { 0 };
        EI_IMPULSE_ERROR err = run_classifier_continuous(&signal, &result, false);
        activeSlicePtr = nullptr;
        if (err != EI_IMPULSE_OK) {
            return false;
        }
        outCiborgueScore = result.classification[ciborgueIdx].value;
        outInferenceMs = (int)(result.timing.dsp + result.timing.classification);
        return true;
    }
};

const int16_t* WakeWordEngine::activeSlicePtr = nullptr;

// Porting Edge Impulse para ESP32-S3 Arduino (usa PSRAM para nao consumir SRAM interna de TLS/Wi-Fi)
EI_IMPULSE_ERROR ei_run_impulse_check_canceled() {
    return EI_IMPULSE_OK;
}

EI_IMPULSE_ERROR ei_sleep(int32_t time_ms) {
    delay(time_ms);
    return EI_IMPULSE_OK;
}

uint64_t ei_read_timer_ms() {
    return (uint64_t)millis();
}

uint64_t ei_read_timer_us() {
    return (uint64_t)micros();
}

void ei_putchar(char c) {
    (void)c;
}

void ei_printf(const char* format, ...) {
    (void)format;
}

void ei_printf_float(float f) {
    (void)f;
}

void* ei_malloc(size_t size) {
    if (size == 0) size = 1;
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(size);
}

void* ei_calloc(size_t nitems, size_t size) {
    size_t total = nitems * size;
    if (total == 0) total = 1;
    void* p = heap_caps_calloc(nitems, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(nitems, size);
}

void ei_free(void* ptr) {
    free(ptr);
}

#if defined(__cplusplus) && EI_C_LINKAGE == 1
extern "C"
#endif
void DebugLog(const char* s) {
    (void)s;
}

#endif // CIBORGUE_WAKE_WORD_ENGINE_H
