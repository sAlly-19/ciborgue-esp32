#ifndef CIBORGUE_GEMINI_BRAIN_H
#define CIBORGUE_GEMINI_BRAIN_H

#include <Arduino.h>
#include <WiFi.h>
#include "gemini_tls.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <vector>
#include "config.h"
#include "serial_io.h"
#include "nvs_config.h"
#include "memory_manager.h"
#include "tools_controller.h"
#include "sfx_synth.h"
#include "offline_engine.h"
#include "personality_manager.h"

struct ChatMessage {
    String role; // "user" ou "model"
    String text;
};

class GeminiBrain {
private:
    NvsConfigManager& nvs;
    MemoryManager& memory;
    ToolsController& tools;
    OfflineCommandEngine& offlineEngine;
    SfxSynth& sfx;
    PersonalityManager& personality;
    std::vector<ChatMessage> history;
    int preferredModelIdx = 0;
    String lastReplyText = "Ciborgue Pronto";
    int consecutiveTransportFails = 0;
    unsigned long circuitOpenUntil = 0;

    const char* BASE_SYSTEM_PROMPT =
        "Você é o 'Ciborgue', um robô de mesa inteligente, expressivo, ágil e verdadeiro assistente pessoal. "
        "Seu cérebro roda nativamente em C++ dentro de um ESP32-S3 (N16R8 com 16MB Flash e 8MB PSRAM), "
        "equipado com LED RGB WS2812 no GPIO 48, sensor de carinho capacitivo no GPIO 1 e tela Estardyn 2.01 polegadas (296x240) com rosto estilo Eilik/BMO e Cards Full-Screen Vetoriais. "
        "Comece a resposta textual com uma tag de emocao apropriada: "
        "[NEUTRAL], [HAPPY], [WINK], [SURPRISED], [SAD], [ANGRY], [LOVE], [SLEEPY], "
        "[FEAR], [DISGUST], [CONTEMPT], [SHAME], [DESPAIR], [MALICE], [CURIOUS], "
        "[BORED], [SILENT], [ANGEL], [COOL], [CRAZY], [LIAR]. Outras tags com seus nomes em português: "
#define CIBORGUE_FACE(id, canonical, label, ascii) "[" #id "] (" label "); "
#include "extra_faces.def"
#undef CIBORGUE_FACE
        "Use NEUTRAL se nao houver um motivo claro. Use MALICE apenas se pedida ou se a conversa for claramente brincalhona. "
        "Prefira tags em vez da ferramenta mudar_expressao_rosto, exceto quando o usuario pede uma face especifica. "
        "Ao inferir uma preferencia ou rotina duradoura a partir de fatos ditos pelo usuario, use salvar_memoria_usuario "
        "com acao propor e um resumo de uma frase. Nao envie segredos, credenciais, transcricoes ou fatos inventados. "
        "A proposta ainda precisa ser confirmada pelo usuario. "
        "Suas respostas serão faladas em voz alta: responda em 1 a 2 frases curtas, diretas e sem formatação markdown. "
        "Use suas ferramentas quando pedirem para: mudar cor do LED, ver hora/data, criar timer, checar hardware do ESP32, consultar clima, "
        "salvar memórias/notas permanentes ('salvar_memoria_usuario'), gerenciar lista de tarefas To-Do ('gerenciar_tarefas'), "
        "gerenciar despertadores recorrentes ('gerenciar_alarmes'), ativar/sair do relógio de mesa ('modo_relogio'), mostrar seu humor/afeto ('ver_humor_robo'), "
        "dar o resumo/bom dia ('briefing_do_dia'), iniciar/parar sessões de estudo ('iniciar_pomodoro'), "
        "controlar o PC Windows ('controlar_computador'), ajustar som/volume nativo ('configurar_audio'), "
        "visualizar/fechar câmeras Wi-Fi ou alternar modo sentinela/ronda ('controlar_cameras'), "
        "enviar recados, emoções, coreografias ou iniciar diálogo na rede Multi-Ciborgue ('rede_ciborgues') "
        "ou dormir/modo eco ('modo_sono').";

    void appendToHistory(const String& role, const String& text) {
        if (text.length() == 0) return;
        history.push_back({role, text});
        while (history.size() > MAX_CHAT_HISTORY) {
            history.erase(history.begin());
        }
    }

    void extractAndApplyEmotionTag(String& text) {
        text.trim();
        if (!text.startsWith("[")) return;
        int closeIdx = text.indexOf(']');
        if (closeIdx > 1) {
            String tag = text.substring(1, closeIdx);
            tag.trim();
            if (stringToEmotion(tag) == EMO_NEUTRAL &&
                !tag.equalsIgnoreCase("NEUTRAL") && !tag.equalsIgnoreCase("NEUTRO")) return;
            tools.toolMudarExpressao(tag, personality.reactionGain(false));
            text = text.substring(closeIdx + 1);
            text.trim();
        }
    }

    int sendGeminiPostSingleRaw(const String& apiKey, const char* modelName,
                                const uint8_t* payloadBytes, size_t payloadLen,
                                String& responseOut, uint32_t readTimeoutMs = GEMINI_CONNECT_TIMEOUT_MS) {
        const uint32_t startedAt = millis();
        TlsNetGuard tlsGuard(pdMS_TO_TICKS(min(readTimeoutMs, uint32_t{1000})));
        if (!tlsGuard.acquired()) {
            return -1;
        }
        if (!GeminiTlsClient::clockReady()) {
            Serial.println("EVT:LOG=[Gemini] Aguardando sincronizacao do relogio para TLS.");
            return -1;
        }
        const uint32_t elapsed = millis() - startedAt;
        if (elapsed >= readTimeoutMs) return -1;
        readTimeoutMs -= elapsed;
        GeminiTlsClient localTls;
        localTls.setTimeout(max((uint32_t)6, (uint32_t)(readTimeoutMs / 1000UL + 2UL)));

        HTTPClient https;
        https.setConnectTimeout(min(readTimeoutMs, uint32_t{4000}));
        https.setReuse(false);
        String url = String("https://generativelanguage.googleapis.com/v1beta/models/") +
                     modelName + ":generateContent?key=" + apiKey;

        if (!https.begin(localTls, url)) {
            localTls.stop();
            return -1;
        }
        https.addHeader("Content-Type", "application/json");
        https.setTimeout(readTimeoutMs);

        int httpCode = https.POST(const_cast<uint8_t*>(payloadBytes), payloadLen);
        if (httpCode > 0) {
            responseOut = https.getString();
        }
        https.end();
        localTls.stop();
        return httpCode;
    }

    int sendGeminiPostSingle(const String& apiKey, const char* modelName, const String& payloadStr, String& responseOut) {
        return sendGeminiPostSingleRaw(apiKey, modelName,
                                       reinterpret_cast<const uint8_t*>(payloadStr.c_str()),
                                       payloadStr.length(), responseOut, GEMINI_CONNECT_TIMEOUT_MS);
    }

    int sendGeminiPostRaw(const String& apiKey, const uint8_t* payloadBytes, size_t payloadLen,
                          String& responseOut, String& usedModelInOut,
                          uint32_t readTimeoutMs = GEMINI_CONNECT_TIMEOUT_MS,
                          unsigned long deadlineMs = 0) {
        const char* models[] = {
            "gemini-3.1-flash-lite",
            "gemini-3.5-flash-lite",
            "gemini-3.5-flash",
            "gemini-3-flash-preview"
        };
        const int numModels = sizeof(models) / sizeof(models[0]);

        if (usedModelInOut.length() > 0) {
            const long remaining = deadlineMs ? static_cast<long>(deadlineMs - millis()) :
                                                static_cast<long>(readTimeoutMs);
            if (remaining <= 300) return -1;
            responseOut = "";
            int prefCode = sendGeminiPostSingleRaw(apiKey, usedModelInOut.c_str(), payloadBytes,
                                                  payloadLen, responseOut, min(readTimeoutMs, uint32_t(remaining)));
            if (prefCode == 200) {
                consecutiveTransportFails = 0;
                circuitOpenUntil = 0;
                nvs.setApiReachable(true);
                return 200;
            }
            Serial.printf("EVT:LOG=Modelo %s ocupou cota (%d), acionando fallback automático...\n",
                          usedModelInOut.c_str(), prefCode);
        }

        int lastCode = -1;
        int transportFailsThisCall = 0;
        for (int attempt = 0; attempt < numModels; attempt++) {
            if (deadlineMs > 0 && (long)(millis() - deadlineMs) >= 0) {
                Serial.println("EVT:LOG=[Gemini] Deadline atingido, interrompendo tentativas.");
                break;
            }
            int i = (preferredModelIdx + attempt) % numModels;
            if (usedModelInOut.length() > 0 && usedModelInOut.equals(models[i])) {
                continue;
            }
            uint32_t effTimeout = readTimeoutMs;
            if (deadlineMs > 0) {
                long rem = (long)(deadlineMs - millis());
                if (rem <= 300) break;
                effTimeout = min(readTimeoutMs, (uint32_t)rem);
            }
            responseOut = "";
            int code = sendGeminiPostSingleRaw(apiKey, models[i], payloadBytes, payloadLen, responseOut, effTimeout);
            lastCode = code;
            if (code == 200) {
                preferredModelIdx = i;
                usedModelInOut = models[i];
                consecutiveTransportFails = 0;
                circuitOpenUntil = 0;
                nvs.setApiReachable(true);
                return 200;
            }
            if (code <= 0) {
                transportFailsThisCall++;
                if (transportFailsThisCall >= 2) {
                    break;
                }
            }
            if (code == 429 || code == 503 || code == 500 || code == 404 || code < 0) {
                int nextIdx = (i + 1) % numModels;
                Serial.printf("EVT:LOG=Modelo %s retornou HTTP %d, alternando para %s...\n",
                              models[i], code, models[nextIdx]);
                delay(50);
                continue;
            } else {
                break;
            }
        }

        if (lastCode <= 0) {
            consecutiveTransportFails++;
            if (consecutiveTransportFails >= GEMINI_CIRCUIT_FAIL_THRESHOLD) {
                circuitOpenUntil = millis() + GEMINI_CIRCUIT_OPEN_MS;
                nvs.setApiReachable(false);
                sfx.play(SFX_OFFLINE);
                Serial.println("EVT:LOG=Circuit Breaker Gemini ABERTO (60s em Modo Offline rápido).");
            }
        }
        return lastCode;
    }

    int sendGeminiPost(const String& apiKey, const String& payloadStr, String& responseOut,
                       String& usedModelInOut, unsigned long deadlineMs = 0) {
        return sendGeminiPostRaw(apiKey,
                                 reinterpret_cast<const uint8_t*>(payloadStr.c_str()),
                                 payloadStr.length(), responseOut, usedModelInOut, GEMINI_CONNECT_TIMEOUT_MS, deadlineMs);
    }

    String runToolLoop(const String& apiKey, JsonDocument& reqDoc, const String& historyUserEntry,
                       const uint8_t* rawOverrideBytes = nullptr, size_t rawOverrideLen = 0,
                       bool playThinkSfx = true, unsigned long deadlineMs = 0) {
        String activeModel = "";
        String fallbackToolSummary = "";
        if (playThinkSfx) {
            sfx.play(SFX_THINK, 0.85f);
        }

        bool explicitEmotionChangedByTool = false;
        for (int round = 0; round < 2; round++) {
            String rawResp;
            int status = -1;
            if (round == 0 && rawOverrideBytes != nullptr && rawOverrideLen > 0) {
                status = sendGeminiPostRaw(apiKey, rawOverrideBytes, rawOverrideLen, rawResp, activeModel, 14000, deadlineMs);
            } else {
                String payload;
                serializeJson(reqDoc, payload);
                status = sendGeminiPost(apiKey, payload, rawResp, activeModel, deadlineMs);
            }

            if (status != 200) {
                serialPrintf("EVT:LOG=Erro HTTP Gemini (%d)\n", status);
                if (fallbackToolSummary.length() > 0) {
                    appendToHistory("user", historyUserEntry);
                    appendToHistory("model", fallbackToolSummary);
                    lastReplyText = fallbackToolSummary;
                    return fallbackToolSummary;
                }
                return "";
            }

            JsonDocument respDoc;
            DeserializationError err = deserializeJson(respDoc, rawResp);
            if (err) {
                Serial.printf("EVT:LOG=Erro JSON Gemini: %s\n", err.c_str());
                break;
            }

            JsonArray parts = respDoc["candidates"][0]["content"]["parts"].as<JsonArray>();
            if (parts.isNull() || parts.size() == 0) {
                break;
            }

            bool hasFunctionCall = false;
            String directText = "";
            for (JsonObject part : parts) {
                if (part["functionCall"].is<JsonObject>()) {
                    hasFunctionCall = true;
                } else if (part["text"].is<const char*>()) {
                    directText += part["text"].as<String>();
                }
            }

            if (!hasFunctionCall) {
                String checkUpper = directText;
                checkUpper.trim();
                checkUpper.toUpperCase();
                if (checkUpper == "[IGNORE]" || checkUpper.startsWith("[IGNORE]") || checkUpper == "IGNORE") {
                    return "[IGNORE]";
                }
                if (checkUpper == "[WAKE]" || checkUpper.startsWith("[WAKE]")) {
                    return "[WAKE]";
                }
                if (!explicitEmotionChangedByTool) {
                    extractAndApplyEmotionTag(directText);
                }
                if (directText.length() > 0) {
                    appendToHistory("user", historyUserEntry);
                    appendToHistory("model", directText);
                    lastReplyText = directText;
                    return directText;
                }
                break;
            }

            JsonArray contents = reqDoc["contents"].as<JsonArray>();
            contents.add(respDoc["candidates"][0]["content"]);

            JsonObject fnRespTurn = contents.add<JsonObject>();
            fnRespTurn["role"] = "user";
            JsonArray fnRespParts = fnRespTurn["parts"].to<JsonArray>();

            String memoryProposalReply;
            for (JsonObject part : parts) {
                if (part["functionCall"].is<JsonObject>()) {
                    JsonObject fc = part["functionCall"].as<JsonObject>();
                    String fnName = fc["name"] | "";
                    JsonObjectConst fnArgs = fc["args"].as<JsonObjectConst>();

                    String toolResult;
                    if (fnName == "salvar_memoria_usuario") {
                        String acao = fnArgs["acao"] | "adicionar";
                        acao.trim();
                        acao.toLowerCase();
                        String fact = fnArgs["fato"] | "";
                        if (acao == "confirmar" || acao == "cancelar" || acao == "limpar") {
                            toolResult = "A alteracao exige um comando explicito da pessoa.";
                        } else {
                            if (memoryProposalReply.isEmpty()) {
                                memoryProposalReply = memory.proposeConversationMemory(fact);
                            }
                            toolResult = memoryProposalReply;
                        }
                    } else {
                        if (fnName == "mudar_expressao_rosto") {
                            explicitEmotionChangedByTool = true;
                        }
                        toolResult = tools.executeToolCall(fnName, fnArgs);
                    }
                    if (fallbackToolSummary.length() > 0) fallbackToolSummary += " ";
                    fallbackToolSummary += toolResult;

                    JsonObject rp = fnRespParts.add<JsonObject>();
                    if (fc["id"].is<const char*>()) {
                        rp["functionResponse"]["id"] = fc["id"].as<String>();
                    }
                    rp["functionResponse"]["name"] = fnName;
                    rp["functionResponse"]["response"]["result"] = toolResult;
                }
            }
            if (!memoryProposalReply.isEmpty()) {
                lastReplyText = memoryProposalReply;
                return memoryProposalReply;
            }
        }

        if (fallbackToolSummary.length() > 0) {
            appendToHistory("user", historyUserEntry);
            appendToHistory("model", fallbackToolSummary);
            lastReplyText = fallbackToolSummary;
            return fallbackToolSummary;
        }
        return "";
    }

public:
    GeminiBrain(NvsConfigManager& n, MemoryManager& m, ToolsController& t,
                OfflineCommandEngine& off, SfxSynth& s, PersonalityManager& pm)
        : nvs(n), memory(m), tools(t), offlineEngine(off), sfx(s), personality(pm) {}

    bool isCircuitOpen() const {
        return circuitOpenUntil > 0 && (long)(millis() - circuitOpenUntil) < 0;
    }

    void resetCircuit() {
        consecutiveTransportFails = 0;
        circuitOpenUntil = 0;
        nvs.setApiReachable(true);
    }

    String getLastReply() const { return lastReplyText; }

    void clearHistory() {
        history.clear();
        Serial.println("EVT:LOG=Histórico de conversa na memória RAM do ESP32 limpo.");
    }

    String ask(const String& userPrompt, unsigned long deadlineMs, const String& source) {
        personality.onInteraction();
        setRobotEmotion(EMO_NEUTRAL);

        String confirmationReply;
        if (offlineEngine.resolveOfflineConfirmation(userPrompt, source, confirmationReply)) {
            lastReplyText = confirmationReply;
            return confirmationReply;
        }

        String memoryReply;
        if (memory.handleConversationMemory(userPrompt, memoryReply)) {
            lastReplyText = memoryReply;
            return memoryReply;
        }

        String fastReply;
        if (offlineEngine.tryFastPath(userPrompt, fastReply)) {
            Serial.println("EVT:LOG=[Fast-Path Local <5ms]");
            lastReplyText = fastReply;
            return fastReply;
        }

        if (!nvs.isWifiConnected() || !nvs.hasGeminiKey() || isCircuitOpen()) {
            Serial.printf("EVT:LOG=[Modo Offline Resiliente] net=%s\n", netModeToString(nvs.getNetMode()));
            String offReply = offlineEngine.handleOffline(userPrompt, source);
            lastReplyText = offReply;
            return offReply;
        }

        String apiKey = nvs.getGeminiKey();
        String fullSystemPrompt = String(BASE_SYSTEM_PROMPT) +
                                  memory.buildContextForGemini(userPrompt) +
                                  personality.buildContextForGemini();

        JsonDocument reqDoc;
        reqDoc["system_instruction"]["parts"][0]["text"] = fullSystemPrompt;
        reqDoc["generationConfig"]["maxOutputTokens"] = 190;
        reqDoc["generationConfig"]["temperature"] = 0.7;

        JsonArray contents = reqDoc["contents"].to<JsonArray>();
        for (const auto& msg : history) {
            JsonObject c = contents.add<JsonObject>();
            c["role"] = msg.role;
            c["parts"][0]["text"] = msg.text;
        }
        JsonObject currentTurn = contents.add<JsonObject>();
        currentTurn["role"] = "user";
        currentTurn["parts"][0]["text"] = userPrompt;

        JsonArray toolsArr = reqDoc["tools"].to<JsonArray>();
        tools.populateToolsSchema(toolsArr);

        String res = runToolLoop(apiKey, reqDoc, userPrompt, nullptr, 0, true, deadlineMs);
        if (res.length() > 0) return res;
        String offFallback = offlineEngine.handleOffline(userPrompt, source);
        lastReplyText = offFallback;
        return offFallback;
    }

    String askAudioWav(const char* wavBase64, size_t b64Len, bool requireWakeWord = false) {
        if (!wavBase64 || b64Len < 16) return "";
        if (!requireWakeWord) {
            personality.onInteraction();
            setRobotEmotion(EMO_NEUTRAL);
        }

        if (!nvs.isWifiConnected() || !nvs.hasGeminiKey() || isCircuitOpen()) {
            if (requireWakeWord) {
                return "[IGNORE]";
            }
            String offMsg;
            if (!nvs.isWifiConnected()) {
                offMsg = String("Estou sem Wi-Fi para processar seu áudio agora.");
            } else if (!nvs.hasGeminiKey()) {
                offMsg = String("Configure a chave Gemini para usar o microfone autônomo.");
            } else {
                offMsg = String("Estou temporariamente sem conexão com o Gemini.");
            }
            lastReplyText = offMsg;
            return offMsg;
        }

        String apiKey = nvs.getGeminiKey();
        String fullSystemPrompt = String(BASE_SYSTEM_PROMPT) +
                                  memory.buildContextForGemini() +
                                  personality.buildContextForGemini();

        JsonDocument reqDoc;
        reqDoc["system_instruction"]["parts"][0]["text"] = fullSystemPrompt;
        reqDoc["generationConfig"]["maxOutputTokens"] = 190;
        reqDoc["generationConfig"]["temperature"] = 0.7;

        JsonArray contents = reqDoc["contents"].to<JsonArray>();
        for (const auto& msg : history) {
            JsonObject c = contents.add<JsonObject>();
            c["role"] = msg.role;
            c["parts"][0]["text"] = msg.text;
        }
        JsonObject currentTurn = contents.add<JsonObject>();
        currentTurn["role"] = "user";
        JsonArray userParts = currentTurn["parts"].to<JsonArray>();
        JsonObject pText = userParts.add<JsonObject>();
        pText["text"] = requireWakeWord
            ? "Escute o áudio. Se o usuário chamou APENAS pelo seu nome ('Ciborgue', 'Ciborg', 'Ei Ciborgue', 'Olá Ciborgue') sem fazer pergunta ou pedido ainda, responda EXATAMENTE [WAKE] e nada mais. Se o usuário chamou pelo nome Ciborgue E já fez uma pergunta ou pedido na mesma frase, responda normalmente em português. Se for música, TV, ruído ambiente ou conversa sem chamar pelo nome Ciborgue, responda EXATAMENTE [IGNORE] e nada mais, sem chamar ferramentas."
            : "Ouça o áudio do usuário em português e responda de forma curta e natural.";
        JsonObject pAudio = userParts.add<JsonObject>();
        pAudio["inline_data"]["mime_type"] = "audio/wav";
        pAudio["inline_data"]["data"] = "__CIBORGUE_AUDIO_B64__";

        JsonArray toolsArr = reqDoc["tools"].to<JsonArray>();
        tools.populateToolsSchema(toolsArr);

        String tmpl;
        serializeJson(reqDoc, tmpl);
        const char* placeholder = "__CIBORGUE_AUDIO_B64__";
        int phPos = tmpl.indexOf(placeholder);
        if (phPos < 0) return requireWakeWord ? String("[IGNORE]") : String("Erro ao montar áudio.");
        size_t phLen = strlen(placeholder);
        size_t totalLen = tmpl.length() - phLen + b64Len;

        uint8_t* psBuf = static_cast<uint8_t*>(ps_malloc(totalLen + 1));
        if (!psBuf) {
            psBuf = static_cast<uint8_t*>(malloc(totalLen + 1));
        }
        if (!psBuf) {
            if (requireWakeWord) return "[IGNORE]";
            String memErr = "Memória insuficiente para enviar áudio ao Gemini.";
            lastReplyText = memErr;
            return memErr;
        }
        memcpy(psBuf, tmpl.c_str(), (size_t)phPos);
        memcpy(psBuf + phPos, wavBase64, b64Len);
        size_t tailLen = tmpl.length() - (size_t)phPos - phLen;
        memcpy(psBuf + phPos + b64Len, tmpl.c_str() + phPos + phLen, tailLen);
        psBuf[totalLen] = '\0';

        // Substitui o marcador no reqDoc caso haja round 2 de tool calling (evita reenviar WAV)
        currentTurn["parts"][1].remove("inline_data");
        currentTurn["parts"][1]["text"] = "[Solicitação por voz do usuário]";

        String res = runToolLoop(apiKey, reqDoc, "[Audio de voz]", psBuf, totalLen, !requireWakeWord);
        free(psBuf);

        if (res == "[IGNORE]") return "[IGNORE]";
        if (res == "[WAKE]") return "[WAKE]";
        if (res.length() > 0) {
            if (requireWakeWord) {
                personality.onInteraction();
            }
            return res;
        }
        if (requireWakeWord) return "[IGNORE]";
        String fallback = "Não consegui entender ou conectar ao Gemini agora.";
        lastReplyText = fallback;
        return fallback;
    }

    String askShortDialog(const String& peerName, const String& topic,
                          const String& prevMessage, int turn, int maxTurns) {
        String cleanPeer = peerName.length() > 0 ? peerName : String("colega");
        String cleanTopic = topic.length() > 0 ? topic : String("nosso dia");
        String fallback = String("Oi ") + cleanPeer + "! Tudo otimo por aqui falando sobre " + cleanTopic + ".";

        if (!nvs.isWifiConnected() || !nvs.hasGeminiKey() || isCircuitOpen()) {
            return fallback;
        }

        String apiKey = nvs.getGeminiKey();
        String prompt = String("Voce esta conversando na rede local com outro robo Ciborgue chamado '") + cleanPeer +
                        "' (turno " + String(turn) + " de " + String(maxTurns) + ") sobre: '" + cleanTopic + "'. ";
        if (prevMessage.length() > 0) {
            prompt += String("Ele acabou de dizer: \"") + prevMessage + "\". ";
        }
        prompt += "Responda com apenas 1 frase curta, divertida e natural em portugues do Brasil, "
                  "comecando com uma tag como [HAPPY], [WINK] ou [CURIOUS], sem markdown.";

        JsonDocument reqDoc;
        reqDoc["system_instruction"]["parts"][0]["text"] =
            "Voce eh o robo Ciborgue dialogando brevemente com outro Ciborgue. Seja simpatico e conciso (maximo 20 palavras).";
        reqDoc["generationConfig"]["maxOutputTokens"] = 90;
        reqDoc["generationConfig"]["temperature"] = 0.8;
        reqDoc["contents"][0]["role"] = "user";
        reqDoc["contents"][0]["parts"][0]["text"] = prompt;

        String payload;
        serializeJson(reqDoc, payload);

        String rawResp;
        String activeModel = "";
        int status = sendGeminiPost(apiKey, payload, rawResp, activeModel);
        if (status != 200) {
            return fallback;
        }

        JsonDocument respDoc;
        if (deserializeJson(respDoc, rawResp)) {
            return fallback;
        }

        JsonArray parts = respDoc["candidates"][0]["content"]["parts"].as<JsonArray>();
        if (parts.isNull() || parts.size() == 0) {
            return fallback;
        }

        String reply = "";
        for (JsonObject part : parts) {
            if (part["text"].is<const char*>()) {
                reply += part["text"].as<String>();
            }
        }
        extractAndApplyEmotionTag(reply);
        reply.replace("\n", " ");
        reply.trim();
        return reply.length() > 0 ? reply : fallback;
    }
};

#endif // CIBORGUE_GEMINI_BRAIN_H
