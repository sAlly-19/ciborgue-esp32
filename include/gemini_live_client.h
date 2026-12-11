#ifndef CIBORGUE_GEMINI_LIVE_CLIENT_H
#define CIBORGUE_GEMINI_LIVE_CLIENT_H

#include <Arduino.h>
#include <atomic>
#include <WiFi.h>
#include "gemini_tls.h"
#include "serial_io.h"
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <mbedtls/base64.h>
#include "config.h"
#include "tools_controller.h"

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

class GeminiLiveClient {
private:
    GeminiTlsClient tlsClient;
    bool connected = false;
    bool authenticationRejected = false;

    uint8_t* rxBuf = nullptr;
    size_t rxCap = 0;
    size_t rxPos = 0;
    bool fragmentedMessage = false;
    static constexpr size_t MaxRxBytes = 524288U;

    uint8_t* txBuf = nullptr;
    size_t txCap = 0;

    uint8_t* txFrameBuf = nullptr;
    size_t txFrameCap = 0;

    static void* psAlloc(size_t bytes) {
        void* p = ps_malloc(bytes);
        return p ? p : malloc(bytes);
    }

    static void* psRealloc(void* ptr, size_t bytes) {
        void* p = ps_realloc(ptr, bytes);
        return p ? p : realloc(ptr, bytes);
    }

    bool ensureBuffers() {
        if (!rxBuf) {
            rxCap = 262144U;
            rxBuf = static_cast<uint8_t*>(psAlloc(rxCap));
            if (!rxBuf) rxCap = 0;
        }
        if (!txBuf) {
            txCap = 24576U;
            txBuf = static_cast<uint8_t*>(psAlloc(txCap));
            if (!txBuf) txCap = 0;
        }
        if (!txFrameBuf) {
            txFrameCap = 24600U;
            txFrameBuf = static_cast<uint8_t*>(psAlloc(txFrameCap));
            if (!txFrameBuf) txFrameCap = 0;
        }
        return rxBuf != nullptr && txBuf != nullptr && txFrameBuf != nullptr;
    }

    bool ensureRxCapacity(size_t needed) {
        if (needed + 1U <= rxCap) return true;
        if (needed + 1U > MaxRxBytes) return false;
        size_t newCap = max(rxCap * 2U, needed + 4096U);
        if (newCap > MaxRxBytes) newCap = MaxRxBytes;
        uint8_t* grown = static_cast<uint8_t*>(psRealloc(rxBuf, newCap));
        if (!grown) return false;
        rxBuf = grown;
        rxCap = newCap;
        return true;
    }

    bool ensureTxFrameCapacity(size_t needed) {
        if (needed <= txFrameCap) return true;
        uint8_t* grown = static_cast<uint8_t*>(psRealloc(txFrameBuf, needed));
        if (!grown) return false;
        txFrameBuf = grown;
        txFrameCap = needed;
        return true;
    }

    bool readExact(uint8_t* dst, size_t len, uint32_t timeoutMs = 2500) {
        size_t got = 0;
        unsigned long start = millis();
        while (got < len) {
            int avail = tlsClient.available();
            if (avail > 0) {
                int n = tlsClient.read(dst + got, min((size_t)avail, len - got));
                if (n > 0) {
                    got += (size_t)n;
                    start = millis();
                    continue;
                }
            }
            if (!tlsClient.connected() && tlsClient.available() == 0) {
                return false;
            }
            if ((millis() - start) > timeoutMs) {
                return false;
            }
            delay(2);
        }
        return true;
    }

    bool sendRawFrame(uint8_t opcode, const uint8_t* data, size_t len) {
        if (!connected && opcode != 0x8) return false;
        size_t hdrLen = 2 + (len >= 126 ? (len <= 65535 ? 2 : 8) : 0) + 4;
        if (!ensureTxFrameCapacity(hdrLen + len)) return false;

        size_t p = 0;
        txFrameBuf[p++] = (uint8_t)(0x80U | (opcode & 0x0FU));
        if (len < 126) {
            txFrameBuf[p++] = (uint8_t)(0x80U | len);
        } else if (len <= 65535) {
            txFrameBuf[p++] = (uint8_t)(0x80U | 126U);
            txFrameBuf[p++] = (uint8_t)((len >> 8) & 0xFFU);
            txFrameBuf[p++] = (uint8_t)(len & 0xFFU);
        } else {
            txFrameBuf[p++] = (uint8_t)(0x80U | 127U);
            uint64_t l64 = (uint64_t)len;
            for (int shift = 56; shift >= 0; shift -= 8) {
                txFrameBuf[p++] = (uint8_t)((l64 >> shift) & 0xFFU);
            }
        }

        uint32_t r = esp_random();
        uint8_t mask[4] = {
            (uint8_t)(r & 0xFFU),
            (uint8_t)((r >> 8) & 0xFFU),
            (uint8_t)((r >> 16) & 0xFFU),
            (uint8_t)((r >> 24) & 0xFFU)
        };
        memcpy(txFrameBuf + p, mask, 4);
        p += 4;

        for (size_t i = 0; i < len; ++i) {
            txFrameBuf[p + i] = data[i] ^ mask[i & 3U];
        }

        size_t total = p + len;
        size_t sent = 0;
        unsigned long start = millis();
        while (sent < total) {
            if (!tlsClient.connected()) {
                disconnect();
                return false;
            }
            size_t w = tlsClient.write(txFrameBuf + sent, total - sent);
            if (w > 0) {
                sent += w;
                start = millis();
            } else {
                if ((millis() - start) > 2000UL) {
                    disconnect();
                    return false;
                }
                delay(2);
            }
        }
        return true;
    }

public:
    ~GeminiLiveClient() {
        disconnect();
        if (rxBuf) free(rxBuf);
        if (txBuf) free(txBuf);
        if (txFrameBuf) free(txFrameBuf);
    }

    bool isConnected() const {
        return connected;
    }

    void disconnect(bool graceful = true) {
        if (connected) {
            connected = false;
            if (graceful && tlsClient.connected()) {
                uint8_t frame[6] = {0x88, 0x80, 0x12, 0x34, 0x56, 0x78};
                tlsClient.write(frame, 6);
            }
        }
        tlsClient.stop();
        rxPos = 0;
        fragmentedMessage = false;
    }

    bool wasAuthenticationRejected() const { return authenticationRejected; }

    bool connect(const String& apiKey, const String& systemPrompt, const String& voiceName, ToolsController& tools,
                 const std::atomic<bool>* canceled = nullptr, bool allowTools = true) {
        disconnect();
        authenticationRejected = apiKey.length() < 10;
        if (authenticationRejected || !ensureBuffers()) return false;

        if (!GeminiTlsClient::clockReady()) {
            Serial.println("EVT:LOG=[Live] Aguardando sincronizacao do relogio para TLS.");
            return false;
        }
        tlsClient.setTimeout(4);
        tlsClient.setHandshakeTimeout(4);
        const char* host = "generativelanguage.googleapis.com";
        {
            TlsNetGuard handshakeGuard(pdMS_TO_TICKS(400));
            if (!handshakeGuard.acquired() || (canceled && canceled->load())) return false;
            if (!tlsClient.connect(host, 443, 4000)) {
                Serial.println("EVT:LOG=[Live] Falha ao abrir TLS em generativelanguage.googleapis.com:443.");
                tlsClient.stop();
                return false;
            }
        }
        if (canceled && canceled->load()) {
            disconnect();
            return false;
        }
        tlsClient.setNoDelay(true);

        uint8_t keyRaw[16];
        for (int i = 0; i < 4; ++i) {
            uint32_t r = esp_random();
            memcpy(keyRaw + i * 4, &r, 4);
        }
        unsigned char keyB64[32];
        size_t keyB64Len = 0;
        mbedtls_base64_encode(keyB64, sizeof(keyB64), &keyB64Len, keyRaw, sizeof(keyRaw));
        keyB64[keyB64Len] = '\0';

        String req;
        req.reserve(320);
        req += "GET /ws/google.ai.generativelanguage.v1beta.GenerativeService.BidiGenerateContent?key=";
        req += apiKey;
        req += " HTTP/1.1\r\nHost: ";
        req += host;
        req += "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ";
        req += reinterpret_cast<const char*>(keyB64);
        req += "\r\nSec-WebSocket-Version: 13\r\n\r\n";

        tlsClient.write(reinterpret_cast<const uint8_t*>(req.c_str()), req.length());

        String statusLine = "";
        unsigned long hsStart = millis();
        String headerAcc = "";
        bool gotHeaders = false;
        while ((millis() - hsStart) < 4000UL && !(canceled && canceled->load())) {
            while (tlsClient.available() > 0 && !(canceled && canceled->load())) {
                char ch = (char)tlsClient.read();
                headerAcc += ch;
                if (statusLine.length() == 0 && ch == '\n') {
                    statusLine = headerAcc;
                }
                if (headerAcc.endsWith("\r\n\r\n")) {
                    gotHeaders = true;
                    break;
                }
                if (headerAcc.length() > 4096) break;
            }
            if (gotHeaders) break;
            if (!tlsClient.connected() && tlsClient.available() == 0) break;
            delay(2);
        }

        const int statusStart = statusLine.indexOf(' ');
        const int status = statusStart >= 0 ? statusLine.substring(statusStart + 1).toInt() : 0;
        if (!gotHeaders || status != 101) {
            authenticationRejected = status == 401 || status == 403;
            Serial.printf("EVT:LOG=[Live] Handshake WebSocket falhou: HTTP %d\n", status);
            tlsClient.stop();
            return false;
        }

        connected = true;
        rxPos = 0;

        PsramJsonAllocator alloc;
        JsonDocument setupDoc(&alloc);
        JsonObject setup = setupDoc["setup"].to<JsonObject>();
        setup["model"] = String("models/") + GEMINI_LIVE_MODEL;

        JsonObject genCfg = setup["generationConfig"].to<JsonObject>();
        genCfg["responseModalities"].add("AUDIO");
        genCfg["speechConfig"]["voiceConfig"]["prebuiltVoiceConfig"]["voiceName"] =
            voiceName.length() > 0 ? voiceName : String(GEMINI_TTS_DEFAULT_VOICE);

        setup["inputAudioTranscription"].to<JsonObject>();
        setup["outputAudioTranscription"].to<JsonObject>();
        JsonObject aad = setup["realtimeInputConfig"]["automaticActivityDetection"].to<JsonObject>();
        aad["disabled"] = false;
        aad["startOfSpeechSensitivity"] = "START_SENSITIVITY_HIGH";
        aad["endOfSpeechSensitivity"] = "END_SENSITIVITY_LOW";
        aad["prefixPaddingMs"] = 200;
        aad["silenceDurationMs"] = 950;
        setup["systemInstruction"]["parts"][0]["text"] = systemPrompt;
        if (allowTools) {
            JsonArray toolsArr = setup["tools"].to<JsonArray>();
            tools.populateToolsSchema(toolsArr);
        }

        size_t setupLen = measureJson(setupDoc);
        if (setupLen + 4U > txCap) {
            uint8_t* grown = static_cast<uint8_t*>(psRealloc(txBuf, setupLen + 64U));
            if (!grown) {
                disconnect();
                return false;
            }
            txBuf = grown;
            txCap = setupLen + 64U;
        }
        serializeJson(setupDoc, reinterpret_cast<char*>(txBuf), txCap);
        if (!sendTextFrame(txBuf, setupLen)) {
            Serial.println("EVT:LOG=[Live] Falha ao enviar setup WebSocket.");
            disconnect();
            return false;
        }

        unsigned long setupStart = millis();
        while ((millis() - setupStart) < 5000UL && !(canceled && canceled->load())) {
            char* msg = nullptr;
            size_t msgLen = 0;
            int rc = pollMessage(msg, msgLen);
            if (rc < 0) {
                Serial.println("EVT:LOG=[Live] Conexao encerrada durante setup.");
                disconnect();
                return false;
            }
            if (rc > 0 && msg && strstr(msg, "setupComplete") != nullptr) {
                Serial.println("EVT:LOG=[Live] Sessao Gemini 3.8 Live conectada!");
                return true;
            }
            delay(5);
        }

        Serial.println("EVT:LOG=[Live] Timeout aguardando setupComplete.");
        disconnect();
        return false;
    }

    bool sendTextFrame(const uint8_t* data, size_t len) {
        return sendRawFrame(0x1, data, len);
    }

    bool sendTextFrame(const String& text) {
        return sendRawFrame(0x1, reinterpret_cast<const uint8_t*>(text.c_str()), text.length());
    }

    bool sendAudioPcm16(const int16_t* pcm, size_t sampleCount) {
        if (!connected || !pcm || sampleCount == 0 || !txBuf) return false;
        const char* prefix = "{\"realtimeInput\":{\"audio\":{\"data\":\"";
        const char* suffix = "\",\"mimeType\":\"audio/pcm;rate=16000\"}}}";
        size_t preLen = strlen(prefix);
        size_t sufLen = strlen(suffix);
        size_t rawBytes = sampleCount * sizeof(int16_t);
        size_t neededB64 = ((rawBytes + 2U) / 3U) * 4U + 8U;
        if (preLen + neededB64 + sufLen > txCap) return false;

        memcpy(txBuf, prefix, preLen);
        size_t b64Len = 0;
        int rc = mbedtls_base64_encode(
            txBuf + preLen,
            txCap - preLen - sufLen,
            &b64Len,
            reinterpret_cast<const uint8_t*>(pcm),
            rawBytes
        );
        if (rc != 0 || b64Len == 0) return false;
        memcpy(txBuf + preLen + b64Len, suffix, sufLen);
        return sendTextFrame(txBuf, preLen + b64Len + sufLen);
    }

    bool sendAudioStreamEnd() {
        static const char msg[] = "{\"realtimeInput\":{\"audioStreamEnd\":true}}";
        return sendTextFrame(reinterpret_cast<const uint8_t*>(msg), sizeof(msg) - 1U);
    }

    bool sendTextInput(const String& text) {
        if (!connected) return false;
        PsramJsonAllocator alloc;
        JsonDocument doc(&alloc);
        doc["realtimeInput"]["text"] = text;
        size_t n = measureJson(doc);
        if (n + 4U > txCap) return false;
        serializeJson(doc, reinterpret_cast<char*>(txBuf), txCap);
        return sendTextFrame(txBuf, n);
    }

    bool sendToolResponses(const String& jsonStr) {
        return sendTextFrame(jsonStr);
    }

    // Retorna: 0 = nada disponivel ainda, 1 = mensagem completa em outPtr/outLen, -1 = desconectado/erro
    int pollMessage(char*& outPtr, size_t& outLen) {
        outPtr = nullptr;
        outLen = 0;
        if (!connected) return -1;
        if (!tlsClient.connected() && tlsClient.available() == 0) {
            disconnect();
            return -1;
        }
        if (tlsClient.available() < 2) {
            return 0;
        }

        while (true) {
            uint8_t hdr[2];
            if (!readExact(hdr, 2, 2000)) {
                disconnect();
                return -1;
            }

            bool fin = (hdr[0] & 0x80U) != 0;
            uint8_t opcode = hdr[0] & 0x0FU;
            bool masked = (hdr[1] & 0x80U) != 0;
            const uint8_t lengthCode = hdr[1] & 0x7FU;
            uint64_t payloadLen = lengthCode;
            const bool control = opcode == 0x8 || opcode == 0x9 || opcode == 0xA;
            const bool data = opcode == 0x0 || opcode == 0x1 || opcode == 0x2;
            if ((hdr[0] & 0x70U) != 0 || masked || (!control && !data) ||
                (control && (!fin || lengthCode > 125)) ||
                (data && ((opcode == 0x0) != fragmentedMessage))) {
                disconnect(false);
                return -1;
            }

            if (payloadLen == 126) {
                uint8_t ext[2];
                if (!readExact(ext, 2, 1500)) {
                    disconnect();
                    return -1;
                }
                payloadLen = ((uint64_t)ext[0] << 8) | (uint64_t)ext[1];
            } else if (payloadLen == 127) {
                uint8_t ext[8];
                if (!readExact(ext, 8, 1500)) {
                    disconnect();
                    return -1;
                }
                payloadLen = 0;
                for (int i = 0; i < 8; ++i) {
                    payloadLen = (payloadLen << 8) | (uint64_t)ext[i];
                }
            }

            if ((lengthCode == 126 && payloadLen < 126U) ||
                (lengthCode == 127 && payloadLen < 65536U) ||
                (data && payloadLen > MaxRxBytes - 1U - rxPos) ||
                (opcode == 0x8 && payloadLen == 1U)) {
                disconnect(false);
                return -1;
            }

            if (opcode == 0x8) { // Close
                uint8_t closeBuf[125];
                if (payloadLen >= 2 && readExact(closeBuf, static_cast<size_t>(payloadLen), 1000)) {
                    const unsigned code = (unsigned(closeBuf[0]) << 8) | closeBuf[1];
                    Serial.printf("EVT:LOG=[Live] WS Close code=%u\n", code);
                }
                disconnect();
                return -1;
            }

            if (opcode == 0x9) { // Ping -> Pong
                uint8_t pingBuf[128];
                size_t toRead = min((size_t)payloadLen, sizeof(pingBuf));
                if (toRead > 0 && !readExact(pingBuf, toRead, 1000)) {
                    disconnect();
                    return -1;
                }
                sendRawFrame(0xA, pingBuf, toRead);
                if (!fin || tlsClient.available() >= 2) continue;
                return 0;
            }

            if (opcode == 0xA) { // Pong
                uint8_t dump[64];
                size_t rem = (size_t)payloadLen;
                while (rem > 0) {
                    size_t n = min(rem, sizeof(dump));
                    if (!readExact(dump, n, 1000)) {
                        disconnect();
                        return -1;
                    }
                    rem -= n;
                }
                if (tlsClient.available() >= 2) continue;
                return 0;
            }

            if (!ensureRxCapacity(rxPos + (size_t)payloadLen)) {
                Serial.printf("EVT:LOG=[Live] Mensagem excedeu PSRAM (%u bytes).\n", (unsigned)(rxPos + payloadLen));
                disconnect();
                return -1;
            }

            if (payloadLen > 0 && !readExact(rxBuf + rxPos, (size_t)payloadLen, 3000)) {
                disconnect();
                return -1;
            }
            rxPos += static_cast<size_t>(payloadLen);
            fragmentedMessage = !fin;

            if (fin) {
                rxBuf[rxPos] = '\0';
                outPtr = reinterpret_cast<char*>(rxBuf);
                outLen = rxPos;
                rxPos = 0;
                return 1;
            }
            if (tlsClient.available() < 2) return 0;
        }
    }
};

#endif // CIBORGUE_GEMINI_LIVE_CLIENT_H
