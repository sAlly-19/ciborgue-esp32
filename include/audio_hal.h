#ifndef CIBORGUE_AUDIO_HAL_H
#define CIBORGUE_AUDIO_HAL_H

#include <Arduino.h>
#include <atomic>
#include <math.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "config.h"

#if ENABLE_PHYSICAL_AUDIO
#include <driver/i2s.h>
#endif

class AudioHAL {
private:
    static constexpr int TxDmaBuffers = 10;
    static constexpr size_t TxDmaFrames = 256;
    bool txReady = false;
    bool rxReady = false;
    SemaphoreHandle_t txMux = nullptr;
    volatile bool txBusy = false;
    volatile bool speechTxBusy = false;
    volatile unsigned long txEndedAtMs = 0;
    volatile unsigned long speechTxEndedAtMs = 0;
    uint32_t currentTxRate = SFX_SAMPLE_RATE;
    float dcPrevIn = 0.0f;
    float dcPrevOut = 0.0f;
    bool dcInitialized = false;

public:
    bool isRxReady() const { return rxReady; }
    bool isTxReady() const { return txReady && txMux; }

    void begin() {
        if (!txMux) {
            txMux = xSemaphoreCreateMutex();
        }
#if ENABLE_PHYSICAL_AUDIO
        // 1. Configuração do Microfone I2S (INMP441, 24-bit em slots de 32-bit) em I2S_NUM_0
        i2s_config_t micConfig = {
            .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
            .sample_rate = VOICE_SAMPLE_RATE,
            .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
            .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
            .communication_format = I2S_COMM_FORMAT_STAND_I2S,
            .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
            .dma_buf_count = 6,
            .dma_buf_len = 320,
            .use_apll = false,
            .tx_desc_auto_clear = false,
            .fixed_mclk = 0
        };
        i2s_pin_config_t micPins = {
            .bck_io_num = PIN_I2S_MIC_SCK,
            .ws_io_num = PIN_I2S_MIC_WS,
            .data_out_num = I2S_PIN_NO_CHANGE,
            .data_in_num = PIN_I2S_MIC_SD
        };
        if (i2s_driver_install(I2S_NUM_0, &micConfig, 0, NULL) == ESP_OK) {
            rxReady = i2s_set_pin(I2S_NUM_0, &micPins) == ESP_OK;
            if (rxReady) i2s_zero_dma_buffer(I2S_NUM_0);
            else i2s_driver_uninstall(I2S_NUM_0);
        }

        // 2. Configuração do Amplificador I2S (MAX98357A) em I2S_NUM_1
        i2s_config_t ampConfig = {
            .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
            .sample_rate = SFX_SAMPLE_RATE,
            .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
            .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
            .communication_format = I2S_COMM_FORMAT_STAND_I2S,
            .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
            .dma_buf_count = TxDmaBuffers,
            .dma_buf_len = TxDmaFrames,
            .use_apll = false,
            .tx_desc_auto_clear = true,
            .fixed_mclk = 0
        };
        i2s_pin_config_t ampPins = {
            .bck_io_num = PIN_I2S_AMP_BCLK,
            .ws_io_num = PIN_I2S_AMP_LRC,
            .data_out_num = PIN_I2S_AMP_DIN,
            .data_in_num = I2S_PIN_NO_CHANGE
        };
        if (i2s_driver_install(I2S_NUM_1, &ampConfig, 0, NULL) == ESP_OK) {
            txReady = i2s_set_pin(I2S_NUM_1, &ampPins) == ESP_OK &&
                      i2s_zero_dma_buffer(I2S_NUM_1) == ESP_OK;
            if (!txReady) i2s_driver_uninstall(I2S_NUM_1);
            currentTxRate = SFX_SAMPLE_RATE;
        }

        Serial.printf("EVT:LOG=Drivers I2S inicializados (INMP441=%s, MAX98357A=%s)\n",
                      rxReady ? "OK" : "ERRO", txReady ? "OK" : "ERRO");
#else
        txReady = false;
        rxReady = false;
        Serial.println("EVT:LOG=Audio I2S em Modo Ponte Virtual PC (ENABLE_PHYSICAL_AUDIO=0)");
#endif
    }

    bool lockTx(TickType_t waitTicks = pdMS_TO_TICKS(1500), bool isSpeech = false) {
        if (!txMux) return true;
        if (xSemaphoreTake(txMux, waitTicks) != pdTRUE) return false;
        txBusy = true;
        speechTxBusy = isSpeech;
        return true;
    }

    void unlockTx() {
        unsigned long now = millis();
        if (speechTxBusy) {
            speechTxEndedAtMs = now;
        }
        speechTxBusy = false;
        txBusy = false;
        txEndedAtMs = now;
        if (txMux) {
            xSemaphoreGive(txMux);
        }
    }

    bool isOutputBusy() const {
        return txBusy;
    }

    bool isInEchoGuard(unsigned long guardMs = VOICE_ECHO_GUARD_MS) const {
        if (txBusy) return true;
        if (txEndedAtMs == 0) return false;
        return (unsigned long)(millis() - txEndedAtMs) < guardMs;
    }

    bool isInSpeechEchoGuard(unsigned long guardMs = VOICE_ECHO_GUARD_MS) const {
        if (speechTxBusy) return true;
        if (speechTxEndedAtMs == 0) return false;
        return (unsigned long)(millis() - speechTxEndedAtMs) < guardMs;
    }

    void setTxSampleRate(uint32_t rate) {
#if ENABLE_PHYSICAL_AUDIO
        if (!txReady) return;
        uint32_t clamped = constrain(rate, (uint32_t)8000, (uint32_t)48000);
        if (clamped != currentTxRate) {
            i2s_zero_dma_buffer(I2S_NUM_1);
            if (i2s_set_clk(I2S_NUM_1, clamped, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_STEREO) == ESP_OK) {
                currentTxRate = clamped;
            }
        }
#else
        (void)rate;
#endif
    }

    bool writePcm(const int16_t* samples, size_t sampleCount) {
#if ENABLE_PHYSICAL_AUDIO
        if (!txReady || samples == nullptr || sampleCount == 0) return false;
        int16_t stereoChunk[512];
        size_t offset = 0;
        while (offset < sampleCount) {
            size_t n = min((size_t)256, sampleCount - offset);
            for (size_t i = 0; i < n; ++i) {
                int16_t s = samples[offset + i];
                stereoChunk[i * 2] = s;
                stereoChunk[i * 2 + 1] = s;
            }
            size_t bytesWritten = 0;
            esp_err_t err = i2s_write(
                I2S_NUM_1,
                stereoChunk,
                n * 2U * sizeof(int16_t),
                &bytesWritten,
                pdMS_TO_TICKS(150)
            );
            if (err != ESP_OK || bytesWritten != n * 2U * sizeof(int16_t)) return false;
            offset += n;
        }
        return true;
#else
        (void)samples;
        (void)sampleCount;
        return true;
#endif
    }

    bool drainVoiceTx(const std::atomic<bool>& canceled) {
#if ENABLE_PHYSICAL_AUDIO
        // Filling a full DMA ring with silence forces the driver to recycle
        // the descriptor containing the last speech frame before returning.
        const int16_t silence[TxDmaFrames] = {};
        for (int block = 0; block < TxDmaBuffers; ++block) {
            if (canceled.load() || !writePcm(silence, TxDmaFrames)) return false;
        }
#else
        (void)canceled;
#endif
        return true;
    }

    void clearTxDma() {
#if ENABLE_PHYSICAL_AUDIO
        if (txReady) {
            i2s_zero_dma_buffer(I2S_NUM_1);
        }
#endif
    }

    void clearRxDma() {
#if ENABLE_PHYSICAL_AUDIO
        if (rxReady) {
            i2s_zero_dma_buffer(I2S_NUM_0);
        }
#endif
    }

    size_t readMicPcm16(int16_t* outSamples, size_t maxSamples, float* rmsOut = nullptr, uint32_t timeoutMs = 60) {
#if ENABLE_PHYSICAL_AUDIO
        if (!rxReady || outSamples == nullptr || maxSamples == 0) {
            if (rmsOut) *rmsOut = 0.0f;
            return 0;
        }
        int32_t rawBuf[256];
        size_t totalRead = 0;
        double sumSq = 0.0;
        while (totalRead < maxSamples) {
            size_t chunkCount = min((size_t)256, maxSamples - totalRead);
            size_t bytesRead = 0;
            esp_err_t err = i2s_read(
                I2S_NUM_0,
                rawBuf,
                chunkCount * sizeof(int32_t),
                &bytesRead,
                pdMS_TO_TICKS(timeoutMs)
            );
            size_t got = bytesRead / sizeof(int32_t);
            if (got == 0) {
                if (err != ESP_OK) break;
                break;
            }
            for (size_t i = 0; i < got; ++i) {
                // INMP441 entrega 24 bits MSB alinhados em palavra de 32 bits; shift 14 traz ganho útil 16-bit
                float x = (float)(rawBuf[i] >> 14);
                if (!dcInitialized) {
                    dcPrevIn = x;
                    dcPrevOut = 0.0f;
                    dcInitialized = true;
                }
                float y = x - dcPrevIn + 0.995f * dcPrevOut;
                dcPrevIn = x;
                dcPrevOut = y;
                if (y > 32767.0f) y = 32767.0f;
                if (y < -32767.0f) y = -32767.0f;
                outSamples[totalRead++] = (int16_t)y;
                sumSq += (double)y * (double)y;
            }
            if (got < chunkCount) break;
        }
        if (rmsOut) {
            *rmsOut = (totalRead > 0) ? (float)sqrt(sumSq / (double)totalRead) : 0.0f;
        }
        return totalRead;
#else
        (void)outSamples;
        (void)maxSamples;
        (void)timeoutMs;
        if (rmsOut) *rmsOut = 0.0f;
        return 0;
#endif
    }

    void playTestTone(float freqHz = 880.0f, uint32_t durMs = 350, int volPct = 55) {
#if ENABLE_PHYSICAL_AUDIO
        if (!txReady) return;
        if (!lockTx(pdMS_TO_TICKS(1500))) return;
        setTxSampleRate(SFX_SAMPLE_RATE);

        const uint32_t totalSamples = max((uint32_t)1, (uint32_t)(((uint64_t)SFX_SAMPLE_RATE * durMs) / 1000ULL));
        const float amplitude = constrain(volPct, 0, 100) / 100.0f * 10000.0f;
        int16_t chunk[256];
        float phase = 0.0f;
        const float step = (2.0f * (float)M_PI * freqHz) / (float)SFX_SAMPLE_RATE;

        uint32_t written = 0;
        while (written < totalSamples) {
            uint32_t n = min((uint32_t)256, totalSamples - written);
            for (uint32_t i = 0; i < n; ++i) {
                float pos = (float)(written + i) / (float)totalSamples;
                float env = 1.0f;
                if (pos < 0.08f) env = pos / 0.08f;
                else if (pos > 0.85f) env = (1.0f - pos) / 0.15f;
                chunk[i] = (int16_t)(sinf(phase) * env * amplitude);
                phase += step;
                if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
            }
            writePcm(chunk, n);
            written += n;
        }
        clearTxDma();
        unlockTx();
#else
        (void)freqHz;
        (void)durMs;
        (void)volPct;
#endif
    }
};

#endif // CIBORGUE_AUDIO_HAL_H
