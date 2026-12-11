#ifndef CIBORGUE_VOICE_MANAGER_H
#define CIBORGUE_VOICE_MANAGER_H

#include <Arduino.h>
#include <atomic>
#include <new>
#include "voice_turn.h"
#include <WiFi.h>
#include "gemini_tls.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <mbedtls/base64.h>
#include <math.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include "config.h"
#include "serial_io.h"
#include "robot_types.h"
#include "audio_hal.h"
#include "nvs_config.h"
#include "display_hal.h"
#include "sfx_synth.h"
#include "gemini_brain.h"
#include "tools_controller.h"
#include "memory_manager.h"
#include "personality_manager.h"
#include "gemini_live_client.h"
#include "wake_word_engine.h"

extern void notifyUserActivity();
extern void setRobotState(RobotState newState);
extern void setRobotEmotion(FaceEmotion newEmotion);
extern void sendTelemetryPacket();
extern bool isRobotSleeping();
extern bool hasExplicitEmotionActive();

class PsramStream : public Stream {
private:
    uint8_t* buf = nullptr;
    size_t cap = 0;
    size_t len = 0;
    size_t maxCap = 0;

    bool ensureCapacity(size_t extra) {
        if (len + extra + 1U <= cap) return true;
        if (cap >= maxCap) return false;
        size_t newCap = cap > 0 ? cap * 2U : 65536U;
        if (newCap < len + extra + 1024U) newCap = len + extra + 1024U;
        if (newCap > maxCap) newCap = maxCap;
        if (len + extra + 1U > newCap) return false;

        uint8_t* grown = nullptr;
        if (!buf) {
            grown = static_cast<uint8_t*>(ps_malloc(newCap));
            if (!grown) grown = static_cast<uint8_t*>(malloc(newCap));
        } else {
            grown = static_cast<uint8_t*>(ps_realloc(buf, newCap));
            if (!grown) grown = static_cast<uint8_t*>(realloc(buf, newCap));
        }
        if (!grown) return false;
        buf = grown;
        cap = newCap;
        return true;
    }

public:
    PsramStream(size_t maxBytes, size_t initialBytes = 262144U) : maxCap(maxBytes) {
        size_t init = min(maxBytes, max((size_t)4096U, initialBytes));
        buf = static_cast<uint8_t*>(ps_malloc(init));
        if (!buf) buf = static_cast<uint8_t*>(malloc(init));
        if (buf) {
            cap = init;
            buf[0] = '\0';
        }
    }

    ~PsramStream() {
        if (buf) {
            free(buf);
            buf = nullptr;
        }
    }

    bool valid() const { return buf != nullptr; }
    uint8_t* data() const { return buf; }
    size_t size() const { return len; }

    uint8_t* release() {
        uint8_t* p = buf;
        buf = nullptr;
        cap = 0;
        len = 0;
        return p;
    }

    size_t write(uint8_t b) override {
        return write(&b, 1);
    }

    size_t write(const uint8_t* src, size_t count) override {
        if (!src || count == 0 || !buf) return 0;
        if (!ensureCapacity(count)) return 0;
        memcpy(buf + len, src, count);
        len += count;
        buf[len] = '\0';
        return count;
    }

    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
};

class LiveAudioRing {
private:
    static constexpr size_t CAPACITY = 480000U; // 20.0s @ 24 kHz mono (960 KB PSRAM)
    int16_t* buf = nullptr;
    size_t head = 0;
    size_t tail = 0;
    size_t count = 0;
    SemaphoreHandle_t mux = nullptr;

public:
    ~LiveAudioRing() {
        if (mux) {
            vSemaphoreDelete(mux);
            mux = nullptr;
        }
        if (buf) {
            free(buf);
            buf = nullptr;
        }
    }

    bool init() {
        if (!mux) mux = xSemaphoreCreateMutex();
        if (!buf) {
            buf = static_cast<int16_t*>(ps_malloc(CAPACITY * sizeof(int16_t)));
            if (!buf) buf = static_cast<int16_t*>(malloc(CAPACITY * sizeof(int16_t)));
        }
        return buf != nullptr && mux != nullptr;
    }

    size_t available() {
        if (!mux) return 0;
        xSemaphoreTake(mux, portMAX_DELAY);
        size_t c = count;
        xSemaphoreGive(mux);
        return c;
    }

    void clear() {
        if (!mux) return;
        xSemaphoreTake(mux, portMAX_DELAY);
        head = 0;
        tail = 0;
        count = 0;
        xSemaphoreGive(mux);
    }

    size_t push(const int16_t* src, size_t n) {
        if (!buf || !src || n == 0 || !mux) return 0;
        xSemaphoreTake(mux, portMAX_DELAY);
        size_t space = CAPACITY - count;
        size_t toWrite = min(n, space);
        if (toWrite > 0) {
            size_t first = min(toWrite, CAPACITY - head);
            memcpy(buf + head, src, first * sizeof(int16_t));
            if (toWrite > first) {
                memcpy(buf, src + first, (toWrite - first) * sizeof(int16_t));
            }
            head = (head + toWrite) % CAPACITY;
            count += toWrite;
        }
        xSemaphoreGive(mux);
        return toWrite;
    }

    size_t pop(int16_t* dst, size_t maxN) {
        if (!buf || !dst || maxN == 0 || !mux) return 0;
        xSemaphoreTake(mux, portMAX_DELAY);
        size_t toRead = min(maxN, count);
        if (toRead > 0) {
            size_t first = min(toRead, CAPACITY - tail);
            memcpy(dst, buf + tail, first * sizeof(int16_t));
            if (toRead > first) {
                memcpy(dst + first, buf, (toRead - first) * sizeof(int16_t));
            }
            tail = (tail + toRead) % CAPACITY;
            count -= toRead;
        }
        xSemaphoreGive(mux);
        return toRead;
    }
};

template <size_t CAPACITY>
class MicCaptureRing {
private:
    int16_t* buf = nullptr;
    size_t head = 0;
    size_t tail = 0;
    size_t count = 0;
    SemaphoreHandle_t mux = nullptr;

public:
    ~MicCaptureRing() {
        if (mux) {
            vSemaphoreDelete(mux);
            mux = nullptr;
        }
        if (buf) {
            free(buf);
            buf = nullptr;
        }
    }

    bool init() {
        if (!mux) mux = xSemaphoreCreateMutex();
        if (!buf) {
            buf = static_cast<int16_t*>(ps_malloc(CAPACITY * sizeof(int16_t)));
            if (!buf) buf = static_cast<int16_t*>(malloc(CAPACITY * sizeof(int16_t)));
        }
        return buf != nullptr && mux != nullptr;
    }

    size_t available() {
        if (!mux) return 0;
        xSemaphoreTake(mux, portMAX_DELAY);
        size_t c = count;
        xSemaphoreGive(mux);
        return c;
    }

    void clear() {
        if (!mux) return;
        xSemaphoreTake(mux, portMAX_DELAY);
        head = 0;
        tail = 0;
        count = 0;
        xSemaphoreGive(mux);
    }

    size_t push(const int16_t* src, size_t n) {
        if (!buf || !src || n == 0 || !mux) return 0;
        xSemaphoreTake(mux, portMAX_DELAY);
        const size_t availableSpace = CAPACITY - count;
        const size_t toWrite = min(n, CAPACITY);
        const int16_t* recent = src + (n - toWrite);
        if (toWrite > availableSpace) {
            const size_t overwritten = toWrite - availableSpace;
            tail = (tail + overwritten) % CAPACITY;
            count -= overwritten;
        }
        const size_t first = min(toWrite, CAPACITY - head);
        memcpy(buf + head, recent, first * sizeof(int16_t));
        if (toWrite > first) {
            memcpy(buf, recent + first, (toWrite - first) * sizeof(int16_t));
        }
        head = (head + toWrite) % CAPACITY;
        count += toWrite;
        xSemaphoreGive(mux);
        return min(n, availableSpace);
    }

    size_t pop(int16_t* dst, size_t maxN) {
        if (!buf || !dst || maxN == 0 || !mux) return 0;
        xSemaphoreTake(mux, portMAX_DELAY);
        size_t toRead = min(maxN, count);
        if (toRead > 0) {
            size_t first = min(toRead, CAPACITY - tail);
            memcpy(dst, buf + tail, first * sizeof(int16_t));
            if (toRead > first) {
                memcpy(dst + first, buf, (toRead - first) * sizeof(int16_t));
            }
            tail = (tail + toRead) % CAPACITY;
            count -= toRead;
        }
        xSemaphoreGive(mux);
        return toRead;
    }
};

class VoiceManager {
private:
    AudioHAL& audio;
    NvsConfigManager& nvs;
    DisplayHAL& display;
    SfxSynth& sfx;
    GeminiBrain& brain;
    ToolsController& tools;
    MemoryManager& memory;
    PersonalityManager& personality;
    volatile RobotState& currentState;
    FaceEmotion& currentEmotion;

    GeminiLiveClient liveClient;
    LiveAudioRing liveRing;
    MicCaptureRing<VOICE_SAMPLE_RATE * (VOICE_PREROLL_MS + VoiceConnectionTiming::TimeoutMs) / 1000U> micRing;
    MicCaptureRing<80000U> wakeRing;
    WakeWordEngine wakeEngine;
    std::atomic<bool> voiceReady{false};
    TaskHandle_t livePlayTaskHandle = nullptr;
    TaskHandle_t micCaptureTaskHandle = nullptr;
    uint8_t* pcmDecodeBuf = nullptr;
    size_t pcmDecodeCap = 0;
    int16_t* liveTxBuf = nullptr;

    std::atomic<bool> micStreamActive{false};
    VoiceTurn voiceTurn;
    uint32_t voiceSession = 0;
    std::atomic<bool> micOverflow{false};
    std::atomic<bool> micSpeechCandidate{false};
    std::atomic<uint32_t> micSpeechStartedAt{0};
    std::atomic<bool> micSpeechConfirmed{false};
    std::atomic<uint32_t> micCapturedThrough{0};
    std::atomic<uint32_t> playbackEpoch{0};
    std::atomic<bool> playbackStarted{false};
    std::atomic<bool> playbackFinished{false};
    std::atomic<bool> playbackFailed{false};
    std::atomic<uint32_t> playbackEndedAt{0};

    struct LiveConnectionAttempt {
        VoiceManager& voice;
        String key;
        String prompt;
        String name;
        bool allowTools;
        std::atomic<bool> canceled{false};
        std::atomic<int> result{0};

        LiveConnectionAttempt(VoiceManager& owner, const String& systemPrompt, bool toolsEnabled)
            : voice(owner), key(owner.nvs.getGeminiKey()), prompt(systemPrompt),
              name(owner.nvs.getTtsVoice()), allowTools(toolsEnabled) {}
    };

    LiveConnectionAttempt* liveConnectionAttempt = nullptr;

    void reapLiveConnection() {
        if (liveConnectionAttempt && liveConnectionAttempt->result.load() != 0) {
            if (liveConnectionAttempt->canceled.load()) liveClient.disconnect(false);
            delete liveConnectionAttempt;
            liveConnectionAttempt = nullptr;
        }
    }

    static void liveConnectTaskEntry(void* arg) {
        auto& attempt = *static_cast<LiveConnectionAttempt*>(arg);
        auto& voice = attempt.voice;
        bool connected = voice.liveClient.connect(attempt.key, attempt.prompt, attempt.name,
                                                  voice.tools, &attempt.canceled, attempt.allowTools);
        attempt.result.store(connected ? 1 : -1);
        vTaskDelete(nullptr);
    }

    void voicePhase(VoiceTurn::Phase phase, RobotState state, const char* subtitle) {
        if (voiceTurn.phase() != phase) {
            voiceTurn.enter(phase);
            serialPrintf("EVT:LOG=[Live] sessao=%lu fase=%u\n",
                         (unsigned long)voiceSession, (unsigned)phase);
        }
        setRobotState(state);
        display.setSubtitle(subtitle);
    }

    void resetMicTurn() {
        micSpeechConfirmed.store(false);
        micHeardSpeechInTurn = false;
    }

    void voiceFailure(const char* cause, bool chirp) {
        serialPrintf("EVT:LOG=[Live] sessao=%lu status=%s\n", (unsigned long)voiceSession, cause);
        display.setSubtitle("Voz indisponível");
        setRobotEmotion(EMO_SAD);
        if (chirp) sfx.play(SFX_OFFLINE, 0.55f);
        delay(450);
        setRobotEmotion(EMO_NEUTRAL);
    }

    bool connectLive(const String& systemPrompt, bool allowTools) {
        reapLiveConnection();
        if (liveConnectionAttempt) {
            voiceFailure("connection_busy", true);
            return false;
        }
        auto* attempt = new (std::nothrow) LiveConnectionAttempt(*this, systemPrompt, allowTools);
        if (!attempt) {
            voiceFailure("connection_memory", true);
            return false;
        }
        liveConnectionAttempt = attempt;
        const VoiceConnectionTiming timing(millis());
        if (xTaskCreatePinnedToCore(liveConnectTaskEntry, "LiveConnect", 12288, attempt,
                                    1, nullptr, 1) != pdPASS) {
            delete attempt;
            liveConnectionAttempt = nullptr;
            voiceFailure("task", true);
            return false;
        }

        bool warned = false;
        while (true) {
            const char* failure = nullptr;
            const uint32_t now = millis();
            const uint32_t elapsed = timing.elapsed(now);
            int result = attempt->result.load();
            if (!nvs.isWifiConnected()) {
                failure = "offline";
            } else if (timing.expired(now)) {
                failure = "timeout";
            } else if (micOverflow.load()) {
                failure = "mic_buffer";
            }
            if (failure) {
                attempt->canceled.store(true);
                micStreamActive = false;
                voiceFailure(failure, !warned || !timing.expired(now));
                return false;
            }
            if (result != 0) {
                reapLiveConnection();
                if (result < 0) {
                    voiceFailure(liveClient.wasAuthenticationRejected() ? "invalid_key" : "connection", true);
                }
                if (result > 0) {
                    serialPrintf("EVT:LOG=[Live] sessao=%lu status=ready ms=%lu\n",
                                 (unsigned long)voiceSession, (unsigned long)elapsed);
                }
                return result > 0;
            }
            if (!warned && timing.slow(now)) {
                warned = true;
                serialPrintf("EVT:LOG=[Live] sessao=%lu status=slow ms=%lu\n",
                             (unsigned long)voiceSession, (unsigned long)elapsed);
                sfx.play(SFX_OFFLINE, 0.45f);
            }
            delay(10);
        }
    }
    std::atomic<bool> micCapturePaused{false};
    std::atomic<bool> micHeardSpeechInTurn{false};
    std::atomic<unsigned long> micLastVoiceMs{0};

    volatile bool liveSessionActive = false;
    std::atomic<bool> livePlaybackEnabled{false};
    std::atomic<bool> liveTurnEnded{false};
    std::atomic<bool> liveAbortPlayback{false};
    std::atomic<bool> livePlayActive{false};
    volatile bool liveTestRequested = false;
    volatile bool wakeResetRequested = false;
    String liveTestPrompt = "";
    SemaphoreHandle_t liveTestMux = nullptr;
    SemaphoreHandle_t prerollMux = nullptr;

    QueueHandle_t ttsQueue = nullptr;
    TaskHandle_t ttsTaskHandle = nullptr;
    TaskHandle_t micTaskHandle = nullptr;

    int16_t* prerollBuf = nullptr;
    size_t prerollSamples = 0;
    size_t prerollWriteIdx = 0;
    size_t prerollFilled = 0;

    int16_t* recordBuf = nullptr;
    size_t maxRecordSamples = 0;

    volatile bool micDiagRequested = false;
    volatile bool micListening = false;
    volatile bool ttsSpeaking = false;
    volatile bool ttsBusy = false;
    volatile int lastMicRms = 0;

    struct FlagGuard {
        volatile bool& flag;
        explicit FlagGuard(volatile bool& f) : flag(f) { flag = true; }
        ~FlagGuard() { flag = false; }
    };
    float noiseFloor = 240.0f;
    unsigned long followUpUntilMs = 0;
    int preferredTtsModelIdx = 0;
    unsigned long ttsModelCooldownUntil[2] = {0, 0};

    static void* psAlloc(size_t bytes) {
        void* ptr = ps_malloc(bytes);
        if (!ptr) ptr = malloc(bytes);
        return ptr;
    }

    static void writeWavHeader(uint8_t* hdr, uint32_t sampleRate, uint16_t channels, uint16_t bitsPerSample, uint32_t dataBytes) {
        uint32_t riffSize = 36U + dataBytes;
        uint32_t byteRate = sampleRate * channels * (bitsPerSample / 8U);
        uint16_t blockAlign = channels * (bitsPerSample / 8U);

        memcpy(hdr, "RIFF", 4);
        memcpy(hdr + 4, &riffSize, 4);
        memcpy(hdr + 8, "WAVE", 4);
        memcpy(hdr + 12, "fmt ", 4);
        uint32_t fmtSize = 16;
        uint16_t audioFmt = 1; // PCM
        memcpy(hdr + 16, &fmtSize, 4);
        memcpy(hdr + 20, &audioFmt, 2);
        memcpy(hdr + 22, &channels, 2);
        memcpy(hdr + 24, &sampleRate, 4);
        memcpy(hdr + 28, &byteRate, 4);
        memcpy(hdr + 32, &blockAlign, 2);
        memcpy(hdr + 34, &bitsPerSample, 2);
        memcpy(hdr + 36, "data", 4);
        memcpy(hdr + 40, &dataBytes, 4);
    }

    static bool extractAudioBase64FromInteractions(const char* json, size_t len, size_t& outStart, size_t& outLen) {
        if (!json || len < 32) return false;
        // Localiza bloco de saída contendo "audio" (compatível com steps[].content[])
        const char* cursor = json;
        const char* end = json + len;
        const char* bestDataStart = nullptr;
        size_t bestDataLen = 0;

        while (cursor < end) {
            const char* keyPos = strstr(cursor, "\"data\"");
            if (!keyPos || keyPos >= end) break;
            const char* p = keyPos + 6;
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
            if (p < end && *p == ':') {
                p++;
                while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
                if (p < end && *p == '"') {
                    p++;
                    const char* q = p;
                    while (q < end && *q != '"') {
                        if (*q == '\\' && (q + 1) < end) q += 2;
                        else q++;
                    }
                    size_t valLen = (size_t)(q - p);
                    // Blocos WAV/PCM em base64 são longos (>128 bytes)
                    if (valLen > bestDataLen) {
                        bestDataStart = p;
                        bestDataLen = valLen;
                    }
                    cursor = q + 1;
                    continue;
                }
            }
            cursor = keyPos + 6;
        }

        if (bestDataStart && bestDataLen >= 64) {
            outStart = (size_t)(bestDataStart - json);
            outLen = bestDataLen;
            return true;
        }
        return false;
    }

    static bool parseWavOrRawPcm(uint8_t* buf, size_t len, uint32_t& sampleRate, uint16_t& channels,
                                 uint16_t& bits, size_t& pcmOffset, size_t& pcmBytes) {
        sampleRate = 24000;
        channels = 1;
        bits = 16;
        pcmOffset = 0;
        pcmBytes = len;

        if (len >= 44 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WAVE", 4) == 0) {
            size_t pos = 12;
            bool gotData = false;
            while (pos + 8 <= len) {
                uint32_t chunkSize = (uint32_t)buf[pos + 4] |
                                     ((uint32_t)buf[pos + 5] << 8) |
                                     ((uint32_t)buf[pos + 6] << 16) |
                                     ((uint32_t)buf[pos + 7] << 24);
                if (memcmp(buf + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= len) {
                    const uint8_t* f = buf + pos + 8;
                    channels = (uint16_t)f[2] | ((uint16_t)f[3] << 8);
                    sampleRate = (uint32_t)f[4] | ((uint32_t)f[5] << 8) | ((uint32_t)f[6] << 16) | ((uint32_t)f[7] << 24);
                    bits = (uint16_t)f[14] | ((uint16_t)f[15] << 8);
                } else if (memcmp(buf + pos, "data", 4) == 0) {
                    pcmOffset = pos + 8;
                    pcmBytes = min((size_t)chunkSize, len - pcmOffset);
                    gotData = true;
                    break;
                }
                size_t nextPos = pos + 8 + chunkSize + (chunkSize & 1U);
                if (nextPos <= pos) break;
                pos = nextPos;
            }
            return gotData && bits == 16 && (channels == 1 || channels == 2) && pcmBytes >= 2;
        }
        return len >= 2;
    }

    void pushPrerollChunk(const int16_t* samples, size_t count) {
        if (!prerollBuf || prerollSamples == 0) return;
        if (prerollMux && xSemaphoreTake(prerollMux, pdMS_TO_TICKS(20)) != pdTRUE) return;
        for (size_t i = 0; i < count; ++i) {
            prerollBuf[prerollWriteIdx] = samples[i];
            prerollWriteIdx = (prerollWriteIdx + 1) % prerollSamples;
            if (prerollFilled < prerollSamples) prerollFilled++;
        }
        if (prerollMux) xSemaphoreGive(prerollMux);
    }

    size_t copyPrerollToRecord() {
        if (!prerollBuf || !recordBuf || prerollFilled == 0) return 0;
        if (prerollMux && xSemaphoreTake(prerollMux, pdMS_TO_TICKS(50)) != pdTRUE) return 0;
        size_t startIdx = (prerollFilled < prerollSamples) ? 0 : prerollWriteIdx;
        size_t copied = min(prerollFilled, maxRecordSamples);
        for (size_t i = 0; i < copied; ++i) {
            recordBuf[i] = prerollBuf[(startIdx + i) % prerollSamples];
        }
        prerollWriteIdx = 0;
        prerollFilled = 0;
        if (prerollMux) xSemaphoreGive(prerollMux);
        return copied;
    }

    void copyPrerollToMicRing() {
        if (!prerollBuf || prerollFilled == 0) return;
        if (prerollMux && xSemaphoreTake(prerollMux, pdMS_TO_TICKS(50)) != pdTRUE) return;
        size_t startIdx = (prerollFilled < prerollSamples) ? 0 : prerollWriteIdx;
        size_t count = prerollFilled;
        int16_t tmp[256];
        size_t pos = 0;
        while (pos < count) {
            size_t n = min((size_t)256, count - pos);
            for (size_t i = 0; i < n; ++i) {
                tmp[i] = prerollBuf[(startIdx + pos + i) % prerollSamples];
            }
            micRing.push(tmp, n);
            pos += n;
        }
        prerollWriteIdx = 0;
        prerollFilled = 0;
        if (prerollMux) xSemaphoreGive(prerollMux);
    }

    bool sendLiveAudioChunk(int16_t* samples, size_t count) {
        if (!samples || count == 0) return true;
        for (size_t i = 0; i < count; ++i) {
            int32_t scaled = (int32_t)((float)samples[i] * 1.5f);
            if (scaled > 32767) scaled = 32767;
            if (scaled < -32767) scaled = -32767;
            samples[i] = (int16_t)scaled;
        }
        return liveClient.sendAudioPcm16(samples, count);
    }

    void synthesizeAndSpeak(const char* textRaw) {
        if (!textRaw) return;
        String text(textRaw);
        text.trim();
        if (text.length() == 0 || nvs.isSfxMuted() || nvs.getSfxVolume() == 0) return;

        if (!nvs.isWifiConnected() || !nvs.hasGeminiKey() || brain.isCircuitOpen()) {
            sfx.play(SFX_WINK, 0.7f);
            return;
        }

        FlagGuard busyGuard(ttsBusy);

        String cleanText = text;
        cleanText.replace("\r", " ");
        cleanText.replace("\n", " ");
        if (cleanText.length() > 320) cleanText = cleanText.substring(0, 320);

        JsonDocument reqDoc;
        JsonArray inp = reqDoc["input"].to<JsonArray>();
        JsonObject turn = inp.add<JsonObject>();
        turn["type"] = "user_input";
        JsonArray content = turn["content"].to<JsonArray>();
        JsonObject part = content.add<JsonObject>();
        part["type"] = "text";
        part["text"] = cleanText;
        JsonArray ann = part["annotations"].to<JsonArray>();
        JsonObject style = ann.add<JsonObject>();
        style["type"] = "speech_metadata";
        style["style"] = "friendly expressive Brazilian Portuguese robot assistant";
        reqDoc["response_format"]["type"] = "audio";
        JsonArray spCfg = reqDoc["generation_config"]["speech_config"].to<JsonArray>();
        JsonObject voiceObj = spCfg.add<JsonObject>();
        voiceObj["voice"] = nvs.getTtsVoice();

        const char* ttsModels[] = { GEMINI_TTS_MODEL, "gemini-3.8-flash-tts" };
        const int numTtsModels = sizeof(ttsModels) / sizeof(ttsModels[0]);
        const size_t maxRespBytes = 768U * 1024U;
        uint8_t* respBuf = nullptr;
        size_t totalRead = 0;
        bool gotAudioResp = false;

        unsigned long nowMs = millis();
        bool anyAvailable = false;
        for (int k = 0; k < numTtsModels; ++k) {
            if (ttsModelCooldownUntil[k] == 0 || (long)(nowMs - ttsModelCooldownUntil[k]) >= 0) {
                anyAvailable = true;
                break;
            }
        }

        for (int offset = 0; offset < numTtsModels; ++offset) {
            int mIdx = (preferredTtsModelIdx + offset) % numTtsModels;
            if (anyAvailable && ttsModelCooldownUntil[mIdx] > 0 && (long)(millis() - ttsModelCooldownUntil[mIdx]) < 0) {
                continue;
            }
            reqDoc["model"] = ttsModels[mIdx];
            String payload;
            serializeJson(reqDoc, payload);

            if (!GeminiTlsClient::clockReady()) {
                Serial.println("EVT:LOG=[TTS] Aguardando sincronizacao do relogio para TLS.");
                break;
            }
            GeminiTlsClient client;
            client.setTimeout(12);
            HTTPClient https;
            https.setReuse(false);
            if (!https.begin(client, "https://generativelanguage.googleapis.com/v1beta/interactions")) {
                client.stop();
                continue;
            }
            https.addHeader("Content-Type", "application/json");
            https.addHeader("x-goog-api-key", nvs.getGeminiKey());
            https.setTimeout(14000);

            int code = https.POST(payload);
            if (code == 200) {
                preferredTtsModelIdx = mIdx;
                ttsModelCooldownUntil[mIdx] = 0;
                int contentLen = https.getSize();
                size_t allocCap = (contentLen > 0 && (size_t)contentLen < maxRespBytes) ? ((size_t)contentLen + 64U) : (384U * 1024U);
                PsramStream respStream(maxRespBytes, allocCap);
                if (!respStream.valid()) {
                    https.end();
                    client.stop();
                    Serial.println("EVT:LOG=[TTS] Falha ao alocar PSRAM para resposta de voz.");
                    return;
                }
                int written = https.writeToStream(&respStream);
                https.end();
                client.stop();
                totalRead = respStream.size();
                respBuf = respStream.release();
                if (written > 0 && totalRead > 0) {
                    respBuf[totalRead] = '\0';
                    gotAudioResp = true;
                    break;
                }
                if (respBuf) {
                    free(respBuf);
                    respBuf = nullptr;
                }
                Serial.printf("EVT:LOG=[TTS] Falha ao ler stream HTTP de voz (rc=%d, bytes=%u).\n", written, (unsigned)totalRead);
                break;
            }

            String errBody = https.getString();
            errBody.replace("\n", " ");
            errBody.replace("\r", " ");
            if (errBody.length() > 140) errBody = errBody.substring(0, 140);
            Serial.printf("EVT:LOG=[TTS] (%s) HTTP %d: %s\n", ttsModels[mIdx], code, errBody.c_str());
            https.end();
            client.stop();
            if (code == 429) {
                ttsModelCooldownUntil[mIdx] = millis() + 600000UL;
                delay(20);
                continue;
            }
            if (code == 503 || code == 404 || code < 0) {
                delay(50);
                continue;
            }
            break;
        }

        if (!gotAudioResp || !respBuf || totalRead == 0) {
            if (respBuf) free(respBuf);
            sfx.play(SFX_WINK, 0.75f);
            return;
        }

        size_t b64Start = 0;
        size_t b64Len = 0;
        if (!extractAudioBase64FromInteractions(reinterpret_cast<const char*>(respBuf), totalRead, b64Start, b64Len)) {
            free(respBuf);
            Serial.println("EVT:LOG=[TTS] Bloco de audio nao encontrado na resposta Gemini.");
            return;
        }

        size_t wavCap = (b64Len * 3U) / 4U + 16U;
        uint8_t* wavBuf = static_cast<uint8_t*>(psAlloc(wavCap));
        if (!wavBuf) {
            free(respBuf);
            return;
        }

        size_t wavLen = 0;
        int decRc = mbedtls_base64_decode(wavBuf, wavCap, &wavLen, respBuf + b64Start, b64Len);
        free(respBuf);
        if (decRc != 0 || wavLen < 64) {
            free(wavBuf);
            Serial.printf("EVT:LOG=[TTS] Erro base64 (%d).\n", decRc);
            return;
        }

        uint32_t sampleRate = 24000;
        uint16_t channels = 1;
        uint16_t bits = 16;
        size_t pcmOffset = 0;
        size_t pcmBytes = 0;
        if (!parseWavOrRawPcm(wavBuf, wavLen, sampleRate, channels, bits, pcmOffset, pcmBytes)) {
            free(wavBuf);
            Serial.println("EVT:LOG=[TTS] Formato WAV/PCM nao suportado.");
            return;
        }
        Serial.printf("EVT:LOG=[TTS] Audio OK: %uHz %uch %ubit (%u bytes)\n",
                      (unsigned)sampleRate, (unsigned)channels, (unsigned)bits, (unsigned)pcmBytes);

        int16_t* pcm = reinterpret_cast<int16_t*>(wavBuf + pcmOffset);
        size_t totalFrames = pcmBytes / (sizeof(int16_t) * channels);
        if (channels == 2) {
            for (size_t i = 0; i < totalFrames; ++i) {
                int32_t mix = ((int32_t)pcm[i * 2] + (int32_t)pcm[i * 2 + 1]) / 2;
                pcm[i] = (int16_t)mix;
            }
        }

        if (audio.lockTx(pdMS_TO_TICKS(3500))) {
            audio.setTxSampleRate(sampleRate);
            ttsSpeaking = true;
            setRobotState(STATE_SPEAK);
            notifyUserActivity();

            int16_t outChunk[256];
            size_t idx = 0;
            while (idx < totalFrames) {
                if (nvs.isSfxMuted()) break;
                size_t n = min((size_t)256, totalFrames - idx);
                float volGain = (float)nvs.getSfxVolume() / 100.0f * 0.70f;
                double sumSq = 0.0;
                int crossings = 0;
                int16_t prev = 0;
                for (size_t i = 0; i < n; ++i) {
                    int32_t scaled = (int32_t)((float)pcm[idx + i] * volGain);
                    if (scaled > 32767) scaled = 32767;
                    if (scaled < -32767) scaled = -32767;
                    int16_t s = (int16_t)scaled;
                    outChunk[i] = s;
                    sumSq += (double)s * (double)s;
                    if (i > 0 && ((prev < 0 && s >= 0) || (prev >= 0 && s < 0))) {
                        crossings++;
                    }
                    prev = s;
                }
                float rms = sqrtf((float)(sumSq / (double)n));
                float amp = constrain(rms / 8500.0f, 0.0f, 1.0f);
                float zcr = constrain((float)crossings / (float)n * 2.5f, 0.0f, 1.0f);
                display.setLipSync(amp, zcr);
                audio.writePcm(outChunk, n);
                idx += n;
            }

            display.setLipSync(0.0f, 0.0f);
            audio.clearTxDma();
            audio.setTxSampleRate(SFX_SAMPLE_RATE);
            ttsSpeaking = false;
            audio.unlockTx();
            if (currentState == STATE_SPEAK) {
                setRobotState(STATE_IDLE);
            }
        }
        free(wavBuf);
    }

    static void ttsTaskEntry(void* arg) {
        static_cast<VoiceManager*>(arg)->ttsTaskLoop();
    }

    void ttsTaskLoop() {
        char* item = nullptr;
        while (true) {
            if (xQueueReceive(ttsQueue, &item, portMAX_DELAY) == pdTRUE) {
                if (item) {
                    synthesizeAndSpeak(item);
                    free(item);
                    item = nullptr;
                }
            }
        }
    }

    void executeRecordAndQuery(bool triggeredByManual) {
        if (!recordBuf || maxRecordSamples == 0) return;

        bool inFollowUp = (followUpUntilMs > 0 && (long)(millis() - followUpUntilMs) < 0);
        bool requireWakeWord = (!triggeredByManual && !inFollowUp);

        micListening = true;
        if (!requireWakeWord) {
            notifyUserActivity();
            setRobotState(STATE_LISTEN);
            display.setSubtitle("Ouvindo...");
        }

        size_t captured = 0;
        if (triggeredByManual) {
            micCapturePaused = true;
            micRing.clear();
            micStreamActive = true;
            sfx.play(SFX_WAKE, 0.7f);
            sfx.waitIdle(280);
            delay(120);
            micRing.clear();
            micCapturePaused = false;
        } else {
            size_t buffered = micRing.available();
            if (buffered > 0) {
                size_t toPop = min(buffered, maxRecordSamples);
                captured = micRing.pop(recordBuf, toPop);
            } else {
                captured = copyPrerollToRecord();
            }
            micRing.clear();
            micCapturePaused = false;
            micStreamActive = true;
        }

        const unsigned long recStartMs = millis();
        unsigned long lastVoiceMs = millis();
        bool heardSpeech = !triggeredByManual;
        float dynThresh = max(noiseFloor * 1.45f + 110.0f, (float)nvs.getMicVadThreshold() * 0.80f);
        const size_t chunkSamples = 192;

        while (captured < maxRecordSamples) {
            size_t avail = min(chunkSamples, maxRecordSamples - captured);
            size_t got = micRing.pop(recordBuf + captured, avail);
            if (got == 0) {
                delay(10);
                continue;
            }
            double sumSq = 0.0;
            for (size_t i = 0; i < got; ++i) {
                double v = (double)recordBuf[captured + i];
                sumSq += v * v;
            }
            float rms = (float)sqrt(sumSq / (double)got);
            lastMicRms = (int)rms;
            captured += got;

            unsigned long now = millis();
            if (rms > dynThresh) {
                lastVoiceMs = now;
                heardSpeech = true;
            } else {
                if (heardSpeech && (now - lastVoiceMs) >= VOICE_SILENCE_STOP_MS && (now - recStartMs) >= 450UL) {
                    break;
                }
                if (!heardSpeech && (now - recStartMs) >= 2400UL) {
                    break;
                }
            }
        }

        micStreamActive = false;
        micCapturePaused = false;
        micRing.clear();
        micListening = false;
        const size_t minSamples = (VOICE_SAMPLE_RATE * 320U) / 1000U;
        if (!heardSpeech || captured < minSamples) {
            if (currentState == STATE_LISTEN) {
                setRobotState(STATE_IDLE);
                display.setSubtitle("Ciborgue Pronto");
            }
            return;
        }

        size_t dataBytes = captured * sizeof(int16_t);
        size_t wavSize = 44U + dataBytes;
        uint8_t* wavBuf = static_cast<uint8_t*>(psAlloc(wavSize));
        if (!wavBuf) {
            if (currentState == STATE_LISTEN) setRobotState(STATE_IDLE);
            return;
        }
        writeWavHeader(wavBuf, VOICE_SAMPLE_RATE, 1, 16, (uint32_t)dataBytes);
        memcpy(wavBuf + 44, recordBuf, dataBytes);

        size_t b64Cap = 0;
        mbedtls_base64_encode(NULL, 0, &b64Cap, wavBuf, wavSize);
        uint8_t* b64Buf = static_cast<uint8_t*>(psAlloc(b64Cap + 4U));
        if (!b64Buf) {
            free(wavBuf);
            if (currentState == STATE_LISTEN) setRobotState(STATE_IDLE);
            return;
        }

        size_t b64Len = 0;
        int encRc = mbedtls_base64_encode(b64Buf, b64Cap + 4U, &b64Len, wavBuf, wavSize);
        free(wavBuf);
        if (encRc != 0 || b64Len == 0) {
            free(b64Buf);
            if (currentState == STATE_LISTEN) setRobotState(STATE_IDLE);
            return;
        }
        b64Buf[b64Len] = '\0';

        if (!requireWakeWord) {
            setRobotState(STATE_THINK);
            display.setSubtitle("Pensando...");
        }
        Serial.printf("EVT:LOG=[Voice] Enviando %.1fs de audio (%u KB) ao Gemini...\n",
                      (float)captured / (float)VOICE_SAMPLE_RATE, (unsigned)(dataBytes / 1024U));

        String reply = brain.askAudioWav(reinterpret_cast<const char*>(b64Buf), b64Len, requireWakeWord);
        free(b64Buf);

        reply.replace("\n", " ");
        reply.trim();
        if (reply == "[WAKE]" || reply == "[IGNORE]" || (requireWakeWord && reply.isEmpty())) {
            Serial.println("EVT:LOG=[Voice] Audio ambiente ignorado (sem wake word Ciborgue).");
            if (currentState == STATE_THINK || currentState == STATE_LISTEN) {
                setRobotState(STATE_IDLE);
            }
            return;
        }
        if (reply.length() == 0) {
            reply = "Pronto!";
        }
        notifyUserActivity();
        followUpUntilMs = millis() + 7000UL;
        if (currentState == STATE_THINK || currentState == STATE_LISTEN) {
            setRobotState(STATE_IDLE);
        }
        display.setSubtitle(reply);
        serialPrintf("EVT:SAY=%s\n", reply.c_str());
        enqueueSpeak(reply);
        requestTelemetryPacket();
    }

    static void micTaskEntry(void* arg) {
        auto* voice = static_cast<VoiceManager*>(arg);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        voice->micTaskLoop();
    }

    String buildLiveSystemPrompt(bool speakOnlyMode) {
        if (speakOnlyMode) {
            return "Você é o Ciborgue, um robô de mesa em português do Brasil. "
                   "Fale em voz alta de forma natural e expressiva apenas a mensagem solicitada pelo usuário, sem comentários extras e sem markdown.";
        }
        String p = "Você é o Ciborgue, um robô de mesa inteligente em português do Brasil. "
                   "Fale de forma natural, expressiva e concisa (sem markdown). "
                   "Use suas ferramentas sempre que pedirem: hora/data, mudar cor de LED, mudar expressão do rosto (50 faces, ex: bravo=ANGRY, feliz=HAPPY, chavoso/oculos=COOL, anjinho=ANGEL, lingua=TONGUE_OUT, rindo muito=LAUGHING_HARD, dormindo=SLEEPY, sapeca=MALICE, piscando=WINK, apaixonado=LOVE, chorando=SAD), "
                   "definir ou cancelar timer, alarme/despertador, Pomodoro, tarefas, salvar/confirmar/cancelar/limpar memória, clima, briefing do dia, modo sono (dormir/eco/acordar), relógio de mesa, humor do robô, áudio/volume, câmeras, controlar computador, rede Multi-Ciborgues ou abrir portal Wi-Fi. ";
        p += "Para usar fatos lembrados, chame consultar_memorias com termos do pedido. ";
        p += memory.buildContextForGemini();
        p += personality.buildContextForGemini();
        return p;
    }

    void extractAndStripInlineAudio(char* msgPtr, size_t& msgLen,
                                    bool& gotAudioTurn, bool& loggedFirstAudio,
                                    unsigned long tPromptSent,
                                    unsigned long& lastActivityMs) {
        if (!msgPtr || msgLen == 0 || !pcmDecodeBuf || pcmDecodeCap < 65536U) return;
        char* cursor = msgPtr;
        while (true) {
            char* inlinePos = strstr(cursor, "\"inlineData\"");
            if (!inlinePos) break;
            char* dataKey = strstr(inlinePos, "\"data\"");
            if (!dataKey) break;
            char* msgEnd = msgPtr + msgLen;
            char* p = dataKey + 6;
            while (p < msgEnd && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
            if (p >= msgEnd || *p != ':') {
                cursor = dataKey + 6;
                continue;
            }
            p++;
            while (p < msgEnd && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
            if (p >= msgEnd || *p != '"') {
                cursor = dataKey + 6;
                continue;
            }
            char* valStart = p + 1;
            char* valEnd = strchr(valStart, '"');
            if (!valEnd || valEnd > msgEnd) break;
            size_t valLen = (size_t)(valEnd - valStart);
            if (valLen >= 4U) {
                size_t off = 0;
                while (off + 4U <= valLen) {
                    size_t chunkB64 = min((size_t)65536U, valLen - off);
                    if (off + chunkB64 < valLen) {
                        chunkB64 &= ~((size_t)3U);
                    }
                    if (chunkB64 < 4U) break;
                    size_t rawBytes = 0;
                    int decRc = mbedtls_base64_decode(
                        pcmDecodeBuf, pcmDecodeCap, &rawBytes,
                        reinterpret_cast<const unsigned char*>(valStart + off), chunkB64
                    );
                    if (decRc == 0 && rawBytes >= 2) {
                        size_t frames = rawBytes / sizeof(int16_t);
                        liveTurnEnded = false;
                        playbackFinished.store(false);
                        liveRing.push(reinterpret_cast<const int16_t*>(pcmDecodeBuf), frames);
                        gotAudioTurn = true;
                        if (!loggedFirstAudio) {
                            loggedFirstAudio = true;
                            Serial.printf("EVT:LOG=[Live] Primeiro audio em %lums\n",
                                          (unsigned long)(millis() - tPromptSent));
                        }
                        lastActivityMs = millis();
                    }
                    off += chunkB64;
                }
                size_t tailLen = (size_t)(msgEnd - valEnd);
                memmove(valStart, valEnd, tailLen + 1U);
                msgLen -= valLen;
                cursor = valStart + 1;
                continue;
            }
            cursor = valEnd + 1;
        }
    }

    static String sanitizeTranscript(String s) {
        s.replace("<no speech detected>", "");
        s.replace("{pause}", "");
        s.replace("<noise>", "");
        s.replace("\r", " ");
        s.replace("\n", " ");
        s.trim();
        return s;
    }

    static void livePlayTaskEntry(void* arg) {
        auto* voice = static_cast<VoiceManager*>(arg);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        voice->livePlayTaskLoop();
    }

    void livePlayTaskLoop() {
        int16_t pcmChunk[256];
        int16_t outChunk[256];

        while (true) {
            if (!livePlaybackEnabled || liveAbortPlayback) {
                delay(8);
                continue;
            }
            if (nvs.isSfxMuted() || nvs.getSfxVolume() == 0) {
                if (liveRing.available() > 0) {
                    liveRing.clear();
                }
                delay(8);
                continue;
            }
            const uint32_t epoch = playbackEpoch.load();
            size_t avail = liveRing.available();
            // Pre-buffer de 350ms (8400 samples @ 24kHz) para eliminar cortes por jitter Wi-Fi/TLS
            if (avail < 8400 && !(liveTurnEnded && avail > 0)) {
                delay(8);
                continue;
            }

            if (!audio.lockTx(pdMS_TO_TICKS(1500), true)) {
                if (epoch == playbackEpoch.load() && !liveAbortPlayback) {
                    playbackFailed.store(true);
                }
                continue;
            }
            livePlayActive = true;
            if (epoch != playbackEpoch.load() || liveAbortPlayback || !livePlaybackEnabled) {
                audio.unlockTx();
                livePlayActive = false;
                continue;
            }
            audio.setTxSampleRate(24000);
            ttsSpeaking = true;
            playbackFinished.store(false);
            playbackStarted.store(true);
            bool writeFailed = false;
            while (true) {
                if (liveAbortPlayback || !livePlaybackEnabled || nvs.isSfxMuted() || nvs.getSfxVolume() == 0) {
                    break;
                }
                size_t got = liveRing.pop(pcmChunk, 256);
                if (got > 0) {
                    float volGain = (float)nvs.getSfxVolume() / 100.0f * 0.70f;
                    double sumSq = 0.0;
                    int crossings = 0;
                    int16_t prev = 0;
                    for (size_t i = 0; i < got; ++i) {
                        int32_t scaled = (int32_t)((float)pcmChunk[i] * volGain);
                        if (scaled > 32767) scaled = 32767;
                        if (scaled < -32767) scaled = -32767;
                        int16_t s = (int16_t)scaled;
                        outChunk[i] = s;
                        sumSq += (double)s * (double)s;
                        if (i > 0 && ((prev < 0 && s >= 0) || (prev >= 0 && s < 0))) crossings++;
                        prev = s;
                    }
                    float rms = sqrtf((float)(sumSq / (double)got));
                    float amp = constrain(rms / 8500.0f, 0.0f, 1.0f);
                    float zcr = constrain((float)crossings / (float)got * 2.5f, 0.0f, 1.0f);
                    display.setLipSync(amp, zcr);
                    if (!audio.writePcm(outChunk, got)) {
                        writeFailed = true;
                        break;
                    }
                } else {
                    // Drain the last burst as soon as TX has caught up to the ring.
                    // Gemini still has to complete the turn before listening resumes.
                    break;
                }
            }

            const bool completed = !liveAbortPlayback && livePlaybackEnabled;
            if (completed && !writeFailed && !audio.drainVoiceTx(liveAbortPlayback)) {
                writeFailed = !liveAbortPlayback.load();
            }
            const uint32_t endedAt = millis();
            display.setLipSync(0.0f, 0.0f);
            audio.clearTxDma();
            audio.setTxSampleRate(SFX_SAMPLE_RATE);
            audio.unlockTx();

            if (epoch == playbackEpoch.load() && writeFailed) playbackFailed.store(true);
            if (epoch == playbackEpoch.load() && completed && !writeFailed && !liveAbortPlayback) {
                playbackEndedAt.store(endedAt);
                playbackFinished.store(true);
            }
            ttsSpeaking = false;
            livePlayActive = false;
        }
    }

    void runLiveSession(bool wakeWordTriggered, const String& initialTextPrompt = "") {
        // Do not open the cloud stream before a local wake or an explicit request.
        if (!wakeWordTriggered && initialTextPrompt.isEmpty()) return;
        ++voiceSession;
        ++playbackEpoch;
        micOverflow.store(false);
        micSpeechConfirmed.store(false);
        micSpeechCandidate.store(false);
        playbackStarted.store(false);
        playbackFinished.store(false);
        playbackFailed.store(false);
        if (wakeWordTriggered) {
            notifyUserActivity();
            display.dismissOverlay();
            setRobotEmotion(EMO_CURIOUS);
            voicePhase(VoiceTurn::Activation, STATE_LISTEN, "Ouvindo...");
        }
        if (!nvs.isWifiConnected() || !nvs.hasGeminiKey()) {
            micStreamActive = false;
            if (wakeWordTriggered) {
                voiceFailure(nvs.isWifiConnected() ? "missing_key" : "offline", true);
            }
            finishLiveSession(false);
            return;
        }

        liveRing.clear();
        liveTurnEnded = false;
        liveAbortPlayback = false;
        livePlaybackEnabled = true;
        liveSessionActive = true;
        micListening = wakeWordTriggered;

        if (!wakeWordTriggered) {
            micStreamActive = false;
            micCapturePaused = true;
            micRing.clear();
        } else {
            // Wake word offline Edge Impulse confirmou "Ciborgue":
            // mantem preroll + captura continua para aceitar "Ciborgue, pergunta" ou "Ciborgue -> bipe -> pergunta"
            notifyUserActivity();
            display.dismissOverlay();
            setRobotState(STATE_LISTEN);
            display.setSubtitle("Ouvindo...");
            sfx.play(SFX_WAKE, 0.55f);
            micCapturePaused = false;
            micStreamActive = true;

        }

        unsigned long tConn0 = millis();
        const bool speakOnlyMode = !wakeWordTriggered;
        String sysPrompt = buildLiveSystemPrompt(speakOnlyMode);
        if (!connectLive(sysPrompt, !speakOnlyMode)) {
            finishLiveSession(false);
            return;
        }
        if (speakOnlyMode) {
            voicePhase(VoiceTurn::Processing, STATE_THINK, "Pensando...");
        } else {
            voicePhase(VoiceTurn::Listening, STATE_LISTEN, "Ouvindo...");
        }

        serialPrintf("EVT:LOG=[Live] Conectado em %lums (buffer mic=%ums).\n",
                      (unsigned long)(millis() - tConn0),
                      (unsigned)((micRing.available() * 1000U) / VOICE_SAMPLE_RATE));

        unsigned long tPromptSent = millis();
        if (initialTextPrompt.length() > 0) {
            tPromptSent = millis();
            liveClient.sendTextInput(initialTextPrompt);
        }

        bool gotAudioTurn = false;
        bool replyPending = false;
        bool replyHadAudio = false;
        uint32_t serverTurnEndedAt = 0;
        bool loggedFirstAudio = false;
        bool sleepRequestedInSession = false;
        String liveTranscript = "";
        String liveInputTranscript;

        unsigned long sessionStartMs = millis();
        unsigned long lastActivityMs = sessionStartMs;
        unsigned long processingStartedMs = sessionStartMs;
        const char* sessionFailure = nullptr;

        auto markProcessing = [&]() {
            if (voiceTurn.phase() == VoiceTurn::Listening) {
                processingStartedMs = millis();
                tPromptSent = processingStartedMs;
                loggedFirstAudio = false;
                voicePhase(VoiceTurn::Processing, STATE_THINK, "Pensando...");
            }
            lastActivityMs = millis();
        };

        while (liveClient.isConnected()) {
            unsigned long now = millis();
            if (now - sessionStartMs >= LIVE_SESSION_MAX_MS) {
                serialPrintf("EVT:LOG=[Live] sessao=%lu status=limit\n", (unsigned long)voiceSession);
                break;
            }
            if (voiceTurn.phase() == VoiceTurn::Processing &&
                now - processingStartedMs >= LIVE_PROCESSING_MAX_MS) {
                sessionFailure = "turn_timeout";
                break;
            }
            if (!nvs.isWifiConnected() || micOverflow.load() || playbackFailed.load()) {
                sessionFailure = !nvs.isWifiConnected() ? "offline" :
                                 micOverflow.load() ? "mic_buffer" : "audio_output";
                break;
            }
            if (playbackStarted.exchange(false)) {
                resetMicTurn();
                micSpeechCandidate.store(false);
                voicePhase(VoiceTurn::Reply, STATE_SPEAK, "Respondendo...");
            }
            if (replyPending && !livePlayActive && liveRing.available() == 0) {
                bool finished = playbackFinished.exchange(false);
                const bool silent = !replyHadAudio || nvs.isSfxMuted() || nvs.getSfxVolume() == 0;
                if (!finished && !silent && uint32_t(now - serverTurnEndedAt) >= 1000U) {
                    sessionFailure = "audio_completion";
                    break;
                }
                if (finished || silent) {
                    uint32_t endedAt = finished ? playbackEndedAt.load() : serverTurnEndedAt;
                    if (speakOnlyMode || sleepRequestedInSession) break;
                    voicePhase(VoiceTurn::Continuation, STATE_LISTEN, "Ouvindo...");
                    voiceTurn.openContinuation(endedAt);
                    serialPrintf("EVT:LOG=[Live] sessao=%lu fim_audio_ms=%lu\n",
                                 (unsigned long)voiceSession, (unsigned long)endedAt);
                    replyPending = false;
                }
            }
            if (voiceTurn.phase() == VoiceTurn::Continuation) {
                bool confirmed = micSpeechConfirmed.load();
                bool candidate = micSpeechCandidate.load();
                uint32_t startedAt = micSpeechStartedAt.load();
                bool startedInWindow = voiceTurn.acceptsSpeech(startedAt, LIVE_SESSION_IDLE_MS);
                if (confirmed && startedInWindow) {
                    voicePhase(VoiceTurn::Listening, STATE_LISTEN, "Ouvindo...");
                } else {
                    const bool pending = candidate && startedInWindow &&
                                         uint32_t(now - startedAt) < 100U;
                    if (voiceTurn.continuationExpired(now, LIVE_SESSION_IDLE_MS,
                                                      pending || voiceTurn.awaitingCapture(
                                                          now, micCapturedThrough.load(), LIVE_SESSION_IDLE_MS))) {
                        break;
                    }
                }
            } else if (voiceTurn.phase() == VoiceTurn::Listening && !replyPending &&
                       !ttsSpeaking && !livePlayActive && liveRing.available() == 0 &&
                       (now - lastActivityMs) >= LIVE_SESSION_IDLE_MS &&
                       !(micHeardSpeechInTurn && (now - micLastVoiceMs) < 2200U)) {
                break;
            }

            // 1. Drena mensagens WebSocket pendentes sem bloquear a captura I2S
            bool drainedAnyMsg = false;
            for (int drainIdx = 0; drainIdx < 16 && millis() - sessionStartMs < LIVE_SESSION_MAX_MS; ++drainIdx) {
                char* msgPtr = nullptr;
                size_t msgLen = 0;
                int rc = liveClient.pollMessage(msgPtr, msgLen);
                if (rc <= 0) break;
                drainedAnyMsg = true;
                if (!msgPtr || msgLen == 0) continue;

                if (strstr(msgPtr, "\"inlineData\"") != nullptr) {
                    markProcessing();
                    extractAndStripInlineAudio(msgPtr, msgLen,
                                               gotAudioTurn, loggedFirstAudio,
                                               tPromptSent, lastActivityMs);
                }

                bool hasControlKeys = (strstr(msgPtr, "\"toolCall\"") != nullptr) ||
                                      (strstr(msgPtr, "\"inputTranscription\"") != nullptr) ||
                                      (strstr(msgPtr, "\"voiceActivity\"") != nullptr) ||
                                      (strstr(msgPtr, "\"outputTranscription\"") != nullptr) ||
                                      (strstr(msgPtr, "\"turnComplete\"") != nullptr) ||
                                      (strstr(msgPtr, "\"generationComplete\"") != nullptr) ||
                                      (strstr(msgPtr, "\"interrupted\"") != nullptr);
                if (!hasControlKeys) {
                    continue;
                }

                JsonDocument doc;
                DeserializationError jErr = deserializeJson(doc, const_cast<const char*>(msgPtr), msgLen);
                if (jErr) {
                    continue;
                }

                const char* voiceActivity = doc["voiceActivity"]["type"] | "";
                if (strcmp(voiceActivity, "ACTIVITY_END") == 0) {
                    markProcessing();
                }

                const String heard = doc["serverContent"]["inputTranscription"]["text"] | "";
                if (!speakOnlyMode && heard.length() && liveInputTranscript.length() < 128) {
                    liveInputTranscript += heard.substring(0, 128 - liveInputTranscript.length());
                }
                JsonObject toolCall = doc["toolCall"].as<JsonObject>();
                if (!toolCall.isNull() && toolCall["functionCalls"].is<JsonArray>()) {
                    if (speakOnlyMode) {
                        // Nao executa ferramentas enquanto o usuario nao chamou pelo nome
                        continue;
                    }
                    markProcessing();
                    JsonDocument respDoc;
                    JsonArray fnResps = respDoc["toolResponse"]["functionResponses"].to<JsonArray>();
                    for (JsonObject fc : toolCall["functionCalls"].as<JsonArray>()) {
                        String fnName = fc["name"] | "";
                        String fnId = fc["id"] | "";
                        JsonObjectConst fnArgs = fc["args"].as<JsonObjectConst>();
                        String toolResult;
                        if (fnName == "salvar_memoria_usuario") {
                            String acao = fnArgs["acao"] | "adicionar";
                            acao.trim();
                            acao.toLowerCase();
                            String fact = fnArgs["fato"] | "";
                            if (acao == "confirmar" || acao == "cancelar") {
                                const char* expected = acao == "confirmar" ? "confirme a memoria" : "cancele a memoria";
                                if (MemoryManager::normalizeMemoryCommand(liveInputTranscript) == expected) {
                                    memory.handleConversationMemory(liveInputTranscript, toolResult);
                                } else {
                                    toolResult = String("Para continuar, diga: ") + expected;
                                }
                            } else if (acao == "limpar") {
                                toolResult = "A limpeza de memorias exige confirmacao pela interface de texto.";
                            } else {
                                toolResult = memory.proposeConversationMemory(fact);
                            }
                        } else {
                            if (fnName == "modo_sono") {
                                String acao = fnArgs["acao"] | "eco";
                                acao.trim();
                                acao.toLowerCase();
                                if (acao != "acordar") {
                                    sleepRequestedInSession = true;
                                }
                            }
                            toolResult = tools.executeToolCall(fnName, fnArgs);
                        }
                        JsonObject r = fnResps.add<JsonObject>();
                        r["id"] = fnId;
                        r["name"] = fnName;
                        r["response"]["result"] = toolResult;
                    }
                    String respOut;
                    serializeJson(respDoc, respOut);
                    liveClient.sendToolResponses(respOut);
                    lastActivityMs = millis();
                }

                JsonObject sc = doc["serverContent"].as<JsonObject>();
                if (!sc.isNull()) {
                    if (sc["interrupted"].is<bool>() && sc["interrupted"].as<bool>()) {
                        liveAbortPlayback = true;
                        ++playbackEpoch;
                        while (livePlayActive) delay(5);
                        playbackStarted.store(false);
                        playbackFinished.store(false);
                        gotAudioTurn = false;
                        replyPending = false;
                        liveRing.clear();
                        liveAbortPlayback = false;
                        liveTurnEnded = false;
                        liveTranscript = "";
                        liveInputTranscript = "";
                        voicePhase(VoiceTurn::Listening, STATE_LISTEN, "Ouvindo...");
                        lastActivityMs = millis();
                    }

                    if (sc["outputTranscription"]["text"].is<const char*>()) {
                        markProcessing();
                        liveTranscript += sc["outputTranscription"]["text"].as<String>();
                        String sub = sanitizeTranscript(liveTranscript);
                        if (sub.length() > 0) {
                            display.setSubtitle(sub);
                        }
                    }

                    if (sc["generationComplete"] | false) {
                        liveTurnEnded = true;
                    }

                    if (sc["turnComplete"].is<bool>() && sc["turnComplete"].as<bool>()) {
                        replyHadAudio = gotAudioTurn;
                        serverTurnEndedAt = millis();
                        replyPending = true;
                        liveTurnEnded = true;
                        if (!replyHadAudio || nvs.isSfxMuted() || nvs.getSfxVolume() == 0) {
                            resetMicTurn();
                            micSpeechCandidate.store(false);
                            micRing.clear();
                        }
                        String spoken = sanitizeTranscript(liveTranscript);
                        liveTranscript = "";
                        liveInputTranscript = "";
                        if (spoken.length() > 0) {
                            serialPrintf("EVT:SAY=%s\n", spoken.c_str());
                        }
                        if (gotAudioTurn) {
                            personality.onInteraction();
                            lastActivityMs = millis();
                        }
                        gotAudioTurn = false;
                        requestTelemetryPacket();
                    }
                }
            }

            if (!liveClient.isConnected()) break;

            // 2. Pausa nao-bloqueante durante fala para evitar eco sem perder DMA RX (ignora SFX curto como SFX_WAKE)
            if (ttsSpeaking || livePlayActive || liveRing.available() > 0 || audio.isInSpeechEchoGuard(320)) {
                micRing.clear();
                lastActivityMs = millis();
                delay(4);
                continue;
            }

            // 3. Drena audio continuo do micRing (incluindo audio falado durante o handshake TLS)
            bool sentAnyTx = false;
            if (voiceTurn.phase() == VoiceTurn::Processing) micRing.clear();
            if (!replyPending && initialTextPrompt.length() == 0 && liveTxBuf != nullptr &&
                voiceTurn.phase() == VoiceTurn::Listening) {
                for (int txIdx = 0; txIdx < 4; ++txIdx) {
                    size_t avail = micRing.available();
                    size_t chunkGoal = (avail >= 1600U) ? 1600U : (avail >= LIVE_CHUNK_SAMPLES ? (size_t)LIVE_CHUNK_SAMPLES : 0U);
                    if (chunkGoal == 0U) break;
                    size_t popped = micRing.pop(liveTxBuf, chunkGoal);
                    if (popped > 0) {
                        sentAnyTx = true;
                        if (!sendLiveAudioChunk(liveTxBuf, popped)) break;
                    }
                }

                const unsigned long captureNow = millis();
                if (micHeardSpeechInTurn && captureNow - micLastVoiceMs < 1000UL) {
                    lastActivityMs = captureNow;
                }
            }

            if (!drainedAnyMsg && !sentAnyTx) {
                delay(4);
            }
        }

        if (!sessionFailure && !liveClient.isConnected()) {
            sessionFailure = nvs.isWifiConnected() ? "disconnected" : "offline";
        }
        finishLiveSession(sleepRequestedInSession);
        if (sessionFailure && !sleepRequestedInSession) {
            voiceFailure(sessionFailure, true);
            display.setSubtitle("Ciborgue Pronto");
        }
    }

    void finishLiveSession(bool sleepRequestedInSession) {
        micStreamActive = false;
        micCapturePaused = false;
        micRing.clear();
        resetMicTurn();
        micSpeechCandidate.store(false);
        liveAbortPlayback = true;
        ++playbackEpoch;
        livePlaybackEnabled = false;
        while (livePlayActive) delay(5);
        liveRing.clear();
        liveTurnEnded = false;
        reapLiveConnection();
        if (!liveConnectionAttempt) liveClient.disconnect();
        liveSessionActive = false;
        micListening = false;
        wakeRing.clear();
        wakeEngine.reset();
        if (!sleepRequestedInSession && !isRobotSleeping()) {
            if (currentState == STATE_LISTEN || currentState == STATE_THINK || currentState == STATE_SPEAK) {
                setRobotState(STATE_IDLE);
                if (!hasExplicitEmotionActive()) {
                    setRobotEmotion(EMO_NEUTRAL);
                }
                display.setSubtitle("Ciborgue Pronto");
            }
        } else if (currentState == STATE_LISTEN || currentState == STATE_THINK || currentState == STATE_SPEAK) {
            setRobotState(STATE_IDLE);
        }
        voiceTurn.enter(VoiceTurn::Rest);
        serialPrintf("EVT:LOG=[Live] sessao=%lu fase=0\n", (unsigned long)voiceSession);
        requestTelemetryPacket();
    }

    static void micCaptureTaskEntry(void* arg) {
        auto* voice = static_cast<VoiceManager*>(arg);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        voice->micCaptureTaskLoop();
    }

    void micCaptureTaskLoop() {
        int16_t chunk[320];
        int activeSpeechFrames = 0;
        int warmupFrames = 0;
        int calFrames = 0;
        double calSum = 0.0;
        bool calibrated = false;
        bool wasBlocked = false;

        while (true) {
            if (micDiagRequested) {
                micDiagRequested = false;
                double sum = 0.0;
                int peak = 0;
                for (int k = 0; k < 30; ++k) {
                    float rms = 0.0f;
                    size_t n = audio.readMicPcm16(chunk, 320, &rms, 40);
                    sum += rms;
                    for (size_t i = 0; i < n; ++i) {
                        int a = abs((int)chunk[i]);
                        if (a > peak) peak = a;
                    }
                }
                int avgRms = (int)(sum / 30.0);
                lastMicRms = avgRms;
                serialPrintf("EVT:LOG=[Mic] Diagnostico INMP441: RMS=%d pico=%d piso=%.0f vad=%s thresh=%u wake=%u%%\n",
                              avgRms, peak, noiseFloor,
                              nvs.isMicVadEnabled() ? "ON" : "OFF",
                              (unsigned)nvs.getMicVadThreshold(),
                              (unsigned)nvs.getWakeThresholdPct());
                requestTelemetryPacket();
                continue;
            }

            float rms = 0.0f;
            size_t got = audio.readMicPcm16(chunk, 320, &rms, 40);
            if (got == 0) {
                delay(10);
                continue;
            }
            lastMicRms = (int)rms;

            if (micStreamActive) {
                bool pauseNow = micCapturePaused || ttsSpeaking || livePlayActive ||
                                (liveRing.available() > 0) || audio.isInSpeechEchoGuard(320);
                if (!pauseNow) {
                    uint32_t capturedAt = millis();
                    if (micRing.push(chunk, got) != got) micOverflow.store(true);
                    // Limiar firme para evitar que ruido ambiente reinicie a janela de 8s apos a fala
                    float contThresh = max(noiseFloor * 1.85f + 180.0f, (float)nvs.getMicVadThreshold());
                    if (rms > contThresh) {
                        if (activeSpeechFrames == 0 && !micSpeechConfirmed.load()) {
                            micSpeechStartedAt.store(capturedAt - (got * 1000U / VOICE_SAMPLE_RATE));
                            micSpeechCandidate.store(true);
                        }
                        if (activeSpeechFrames < 3) ++activeSpeechFrames;
                        if (activeSpeechFrames == 3) {
                            micLastVoiceMs = capturedAt;
                            micHeardSpeechInTurn = true;
                            micSpeechConfirmed.store(true);
                        }
                    } else {
                        activeSpeechFrames = 0;
                        micSpeechCandidate.store(false);
                    }
                    micCapturedThrough.store(capturedAt);
                } else {
                    activeSpeechFrames = 0;
                    micSpeechCandidate.store(false);
                }
                continue;
            }
            activeSpeechFrames = 0;

            bool blocked = audio.isInEchoGuard(VOICE_ECHO_GUARD_MS) ||
                           sfx.isBusy() ||
                           ttsBusy ||
                           ttsSpeaking ||
                           (currentState == STATE_THINK) ||
                           (currentState == STATE_SPEAK) ||
                           (currentState == STATE_PORTAL);
            if (blocked) {
                wasBlocked = true;
                delay(10);
                continue;
            }
            if (wasBlocked) {
                wasBlocked = false;
                wakeRing.clear();
                wakeResetRequested = true;
            }

            if (!calibrated) {
                if (warmupFrames < 20) {
                    warmupFrames++;
                    continue;
                }
                calSum += rms;
                calFrames++;
                if (calFrames >= 45) {
                    noiseFloor = constrain((float)(calSum / (double)calFrames), 80.0f, 1800.0f);
                    calibrated = true;
                    Serial.printf("EVT:LOG=[Mic] Piso de ruido INMP441 calibrado: %.0f\n", noiseFloor);
                }
                continue;
            }

            pushPrerollChunk(chunk, got);

            if (!nvs.isMicVadEnabled()) {
                noiseFloor = constrain(0.985f * noiseFloor + 0.015f * rms, 60.0f, 1800.0f);
                continue;
            }

            // Modo padrao: Edge Impulse offline no Core 1 (nao abre Gemini Live com ruido)
            if (wakeEngine.isReady()) {
                wakeRing.push(chunk, got);
                float quietCeil = max(noiseFloor * 1.60f + 120.0f, (float)nvs.getMicVadThreshold());
                if (rms < quietCeil) {
                    noiseFloor = constrain(0.985f * noiseFloor + 0.015f * rms, 60.0f, 1800.0f);
                }
                continue;
            }


        }
    }

    void micTaskLoop() {
        while (true) {
            reapLiveConnection();
            if (wakeResetRequested) {
                wakeResetRequested = false;
                wakeEngine.reset();
            }

            if (ttsQueue) {
                char* speakItem = nullptr;
                if (xQueueReceive(ttsQueue, &speakItem, 0) == pdTRUE && speakItem) {
                    String phrase(speakItem);
                    free(speakItem);
                    phrase.trim();
                    if (phrase.length() > 0) {
                        runLiveSession(false, "Fale em voz alta exatamente isto: " + phrase);
                    }
                    continue;
                }
            }

            if (liveTestRequested) {
                String testTxt;
                if (liveTestMux && xSemaphoreTake(liveTestMux, pdMS_TO_TICKS(200)) == pdTRUE) {
                    liveTestRequested = false;
                    testTxt = liveTestPrompt;
                    liveTestPrompt = "";
                    xSemaphoreGive(liveTestMux);
                }
                if (testTxt.length() > 0) {
                    runLiveSession(false, testTxt);
                }
                continue;
            }

            if (nvs.isMicVadEnabled() && isWakeReady() && !liveSessionActive &&
                wakeRing.available() >= WakeWordEngine::SLICE_SAMPLES) {
                int16_t* sliceBuf = wakeEngine.getSliceBuffer();
                // Descarta slices atrasados se houve bloqueio de rede/TLS no Core 1
                while (sliceBuf && wakeRing.available() > WakeWordEngine::SLICE_SAMPLES * 2U) {
                    wakeRing.pop(sliceBuf, WakeWordEngine::SLICE_SAMPLES);
                }
                if (sliceBuf && wakeRing.pop(sliceBuf, WakeWordEngine::SLICE_SAMPLES) == WakeWordEngine::SLICE_SAMPLES) {
                    float score = 0.0f;
                    int infMs = 0;
                    if (wakeEngine.runSlice(sliceBuf, score, infMs)) {
                        const float thresh = nvs.getWakeThreshold();
                        if (score >= thresh) {
                            serialPrintf("EVT:LOG=[Wake] Ciborgue detectado! score=%.2f (>= %.2f) inf=%dms\n",
                                         score, thresh, infMs);
                            wakeEngine.reset();
                            wakeRing.clear();
                            micCapturePaused = true;
                            micStreamActive = true;
                            micRing.clear();
                            copyPrerollToMicRing();
                            micLastVoiceMs = millis();
                            micHeardSpeechInTurn = true;
                            micCapturePaused = false;
                            runLiveSession(true);
                            continue;
                        } else if (score >= 0.45f) {
                            serialPrintf("EVT:LOG=[Wake] score ciborgue=%.2f (limite=%.2f, inf=%dms)\n",
                                         score, thresh, infMs);
                        }
                    }
                }
                continue;
            }

            delay(10);
        }
    }

public:
    VoiceManager(AudioHAL& a, NvsConfigManager& n, DisplayHAL& d, SfxSynth& s, GeminiBrain& b,
                 ToolsController& t, MemoryManager& m, PersonalityManager& pm,
                 volatile RobotState& st, FaceEmotion& emo)
        : audio(a), nvs(n), display(d), sfx(s), brain(b), tools(t), memory(m), personality(pm),
          currentState(st), currentEmotion(emo) {}

    void begin() {
#if ENABLE_PHYSICAL_AUDIO
        if (isVoiceReady()) return;
        if (!audio.isRxReady() || !audio.isTxReady()) {
            serialWriteLine("EVT:LOG=[Voice] I2S indisponivel.");
            return;
        }
        prerollSamples = (VOICE_SAMPLE_RATE * VOICE_PREROLL_MS) / 1000U;
        maxRecordSamples = (size_t)VOICE_SAMPLE_RATE * (size_t)VOICE_MAX_RECORD_SEC;
        prerollBuf = static_cast<int16_t*>(psAlloc(prerollSamples * sizeof(int16_t)));
        recordBuf = static_cast<int16_t*>(psAlloc(maxRecordSamples * sizeof(int16_t)));
        if (prerollBuf) memset(prerollBuf, 0, prerollSamples * sizeof(int16_t));

        const bool liveBufferReady = liveRing.init();
        const bool captureBufferReady = micRing.init();
        const bool wakeReady = wakeRing.init() && wakeEngine.begin();
        if (wakeReady) {
            serialPrintf("EVT:LOG=[Wake] Edge Impulse 'ciborgue' pronto (slice=%u, thresh=%u%%)\n",
                         (unsigned)WakeWordEngine::SLICE_SAMPLES,
                         (unsigned)nvs.getWakeThresholdPct());
        } else {
            serialWriteLine("EVT:LOG=[Wake] Detector local indisponivel; escuta por microfone desativada.");
        }
        if (!liveTestMux) liveTestMux = xSemaphoreCreateMutex();
        if (!prerollMux) prerollMux = xSemaphoreCreateMutex();
        pcmDecodeCap = 98304U;
        pcmDecodeBuf = static_cast<uint8_t*>(psAlloc(pcmDecodeCap));
        liveTxBuf = static_cast<int16_t*>(psAlloc(1600U * sizeof(int16_t)));
        ttsQueue = xQueueCreate(4, sizeof(char*));
        if (!liveBufferReady || !captureBufferReady || !prerollBuf || !prerollMux ||
            !liveTestMux || !pcmDecodeBuf || !liveTxBuf || !ttsQueue) {
            serialWriteLine("EVT:LOG=[Voice] Falha ao alocar recursos do pipeline Live.");
            return;
        }
        if (xTaskCreatePinnedToCore(livePlayTaskEntry, "LivePlayTask", 6144, this, 3,
                                    &livePlayTaskHandle, 0) != pdPASS ||
            xTaskCreatePinnedToCore(micCaptureTaskEntry, "MicCaptureTask", 4096, this, 3,
                                    &micCaptureTaskHandle, 0) != pdPASS ||
            xTaskCreatePinnedToCore(micTaskEntry, "VoiceMicTask", 16384, this, 1,
                                    &micTaskHandle, 1) != pdPASS) {
            for (TaskHandle_t* handle : {&livePlayTaskHandle, &micCaptureTaskHandle, &micTaskHandle}) {
                if (*handle) vTaskDelete(*handle);
                *handle = nullptr;
            }
            serialWriteLine("EVT:LOG=[Voice] Falha ao criar tarefas do pipeline Live.");
            return;
        }
        voiceReady.store(true);
        xTaskNotifyGive(livePlayTaskHandle);
        xTaskNotifyGive(micCaptureTaskHandle);
        xTaskNotifyGive(micTaskHandle);
        serialWriteLine("EVT:LOG=[Voice] Pipeline I2S Live pronto.");
#else
        Serial.println("EVT:LOG=[Voice] Pipeline de voz fisica desativado (ENABLE_PHYSICAL_AUDIO=0)");
#endif
    }

    bool enqueueSpeak(const String& text) {
#if ENABLE_PHYSICAL_AUDIO
        if (!isVoiceReady() || liveSessionActive || livePlayActive || !ttsQueue || nvs.isSfxMuted() || nvs.getSfxVolume() == 0) return false;
        String clean = text;
        clean.trim();
        if (clean.length() == 0) return false;
        char* copy = strdup(clean.c_str());
        if (!copy) return false;
        if (xQueueSend(ttsQueue, &copy, 0) != pdPASS) {
            free(copy);
            return false;
        }
        return true;
#else
        (void)text;
        return false;
#endif
    }

    void triggerLiveTextTest(const String& text) {
#if ENABLE_PHYSICAL_AUDIO
        if (isVoiceReady() && liveTestMux && xSemaphoreTake(liveTestMux, pdMS_TO_TICKS(200)) == pdTRUE) {
            liveTestPrompt = text;
            liveTestRequested = true;
            xSemaphoreGive(liveTestMux);
        }
#else
        (void)text;
#endif
    }

    bool isVoiceReady() const {
#if ENABLE_PHYSICAL_AUDIO
        return voiceReady.load();
#else
        return false;
#endif
    }

    bool isWakeReady() const { return isVoiceReady() && wakeEngine.isReady(); }

    void runMicDiagnostic() {
#if ENABLE_PHYSICAL_AUDIO
        micDiagRequested = true;
#endif
    }

    void runSpeakerDiagnostic() {
#if ENABLE_PHYSICAL_AUDIO
        int vol = max(35, (int)nvs.getSfxVolume());
        audio.playTestTone(523.25f, 140, vol);
        audio.playTestTone(659.25f, 140, vol);
        audio.playTestTone(783.99f, 220, vol);
        Serial.printf("EVT:LOG=[Audio] Teste de alto-falante MAX98357A concluido (vol=%d%%).\n", vol);
#endif
    }

    int getLastMicRms() const { return lastMicRms; }
    bool isListening() const { return micListening; }
    bool isSpeaking() const { return ttsSpeaking; }
};

#endif // CIBORGUE_VOICE_MANAGER_H
