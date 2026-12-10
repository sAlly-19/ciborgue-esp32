# Plano de Correção — Ciborgue ESP32-S3 + Bancada Python

**Data:** 09/12/2026  
**Referência:** [AUDITORIA_COMPLETA.md](file:///c:/Users/aliss/Desktop/ESP-32/ciborgue-esp32/docs/AUDITORIA_COMPLETA.md)  
**Status:** Proposta aprovada em entrevista (`/grill-me`), aguardando autorização para aplicar no código.

---

## Decisões de Design Alinhadas

1. **Chirps Aleatórios (`sfx_idle`):** Tocar a cada **2 a 4 minutos** (`120.000 ms` a `240.000 ms`) enquanto estiver **Acordado (`PWR_AWAKE`)** e **baixinho no Modo Eco (`PWR_ECO_SLEEPY`)**, ficando em silêncio total apenas quando estiver **Dormindo (`PWR_LIGHT_SLEEP`)**.
2. **Face e Cor de LED Pedidas:**
   - **Por voz (`mudar_expressao_rosto`):** Exibir a face pedida **imediatamente** (sem cobri-la com `EMO_CURIOUS` durante os 8s pós-fala, mantendo o microfone ouvindo!) por **20 segundos**, voltando depois a `EMO_NEUTRAL`.
   - **Pelo app ou bancada (`CMD:EMOTION=` / `/api/emotion`):** Manter a face fixa até novo comando de face ou até entrar em Eco/Sono.
   - **Cor de LED (`mudar_cor_led` / `RGB:`):** Preservar a cor customizada após `STATE_SPEAK`/`STATE_LISTEN` (não resetar em `setRobotState`).
3. **Bancada Python (`ciborgue.py`):** Desativar por padrão microfone, SFX e TTS locais do PC — tudo roteado **100% ao ESP32-S3** (`CMD:LISTEN`, `CMD:SAY=`, `CMD:TTS_VOICE=`), sem acordar o robô ao conectar no Wi-Fi.
4. **Carinho no `GPIO 1` Dormindo:** Faz reação fofa de carinho (`EMO_LOVE` + som `SFX_LOVE` local em brilho suave `20`) por 5s e **volta a dormir (`EMO_SLEEPY`)** — só acorda de vez com `"Ciborgue"` ou botão.
5. **Som do Carinho (`GPIO 1`):** Usar sempre o som sintetizado local (`SFX_LOVE` / `SFX_HAPPY` no I2S, 100% offline e ilimitado) + corações/legenda na tela, sem gastar cota de TTS.
6. **Alarmes, Timers e Mesh durante o Sono (`LIGHT_SLEEP`):** Todos os três (**Alarmes, Timers e outros Ciborgues na rede via Mesh**) acordam o robô e tocam/falam normalmente mesmo quando ele estiver dormindo.

---

## Etapa 1 — Wake Word `"Ciborgue"`, Escuta Pós-Fala de 8s e Sono Conectado (Firmware)

### 1.1. Separar Echo Guard de Fala vs SFX Curto e Corrigir Transição Pós-Handshake TLS (`include/audio_hal.h`, `include/voice_manager.h`)
Evita que o `SFX_WAKE` corte 535 ms da pergunta ou apague o `micRing` (`F-04`), evita salto prematuro para `STATE_THINK` após o handshake TLS (`F-05`), protege `prerollBuf` com mutex (`F-01`), limpa `wakeRing` pós-SFX (`F-02`), corrige deadlock em Mudo/Volume 0 (`F-09`) e corrige `"Ciborgue, vai dormir"` acordando na própria resposta `"Boa noite"` (`F-11`).

```cpp
// Em include/audio_hal.h — separar timestamp de fala longa (TTS/Live) de SFX curto:
volatile unsigned long speechTxEndedAtMs = 0;

void markSpeechOutput() {
    speechTxEndedAtMs = millis();
}

bool isInSpeechEchoGuard(unsigned long guardMs = 350UL) const {
    if (txBusy && speechTxActive) return true;
    unsigned long ended = speechTxEndedAtMs;
    if (ended == 0) return false;
    return (unsigned long)(millis() - ended) < guardMs;
}
```

```cpp
// Em include/voice_manager.h — dentro de runLiveSession():
// 1) Logo após liveClient.connect() concluir:
const bool spokeDuringHandshake = (millis() - micLastVoiceMs) < 650UL && micRing.available() > prerollSamples;
if (!spokeDuringHandshake) {
    // Usuário disse apenas "Ciborgue" e aguardou o rosto Curious para perguntar:
    micHeardSpeechInTurn = false;
    micLastVoiceMs = millis();
}

// 2) No loop de pausa de eco (linha ~1351), usar isInSpeechEchoGuard (NÃO limpar micRing por SFX curto!):
if (ttsSpeaking || livePlayActive || liveRing.available() > 0 || audio.isInSpeechEchoGuard(320)) {
    if (!manualListenRequested) {
        micRing.clear();
        micHeardSpeechInTurn = false;
    }
    lastActivityMs = millis();
    delay(4);
    continue;
}

// 3) Em livePlayTaskLoop() — evitar deadlock quando Mudo ou Volume 0 (F-09) e NÃO chamar notifyUserActivity() (F-11):
if (!liveSessionActive || !livePlaybackEnabled || liveRing.available() == 0) {
    delay(8);
    continue;
}
if (nvs.isSfxMuted() || nvs.getSfxVolume() == 0) {
    liveRing.clear();
    if (liveTurnEnded && currentState == STATE_THINK) {
        setRobotState(STATE_LISTEN);
        display.setSubtitle("Ouvindo...");
    }
    delay(8);
    continue;
}
// REMOVER notifyUserActivity() ao iniciar STATE_SPEAK em LivePlayTask e synthesizeAndSpeak!

// 4) Se modo_sono("dormir" | "eco") foi acionado na sessão Live (power.hasPendingOrActiveSleep()):
// assim que liveTurnEnded && !livePlayActive && liveRing.available() == 0, encerrar sessão Live sem abrir 8s de STATE_LISTEN!
if (power.isSleepingStage() && playedAudioInSession && liveTurnEnded && !livePlayActive && liveRing.available() == 0) {
    forceExitSession = true;
    break;
}
```

```cpp
// Em include/voice_manager.h — ao encerrar runLiveSession() após 8s:
if (!power.isSleepingStage()) {
    setRobotState(STATE_IDLE);
    if (!personality.hasPinnedOrVoiceHoldEmotion()) {
        setRobotEmotion(EMO_NEUTRAL);
    }
    display.setSubtitle("Ciborgue Pronto");
}
```

---

## Etapa 2 — Faces Pedidas (20s Voz / Fixa App), LED Persistente, Chirps (2–4 min) e Touch `GPIO 1` (Firmware)

### 2.1. Preservar Face Pedida e Evitar Vazamento de Acessórios em `STATE_LISTEN` (`include/personality_manager.h`, `include/display_hal.h`, `src/main.cpp`)

```cpp
// Em include/personality_manager.h:
unsigned long voiceHoldUntilMs = 0;
bool manualEmotionPinned = false;

void holdEmotionFromVoice(unsigned long durationMs = 20000UL) {
    manualEmotionPinned = false;
    voiceHoldUntilMs = millis() + durationMs;
    reactionActive = true;
    reactionStartedAt = millis();
}

void pinManualEmotion(FaceEmotion emo) {
    manualEmotionPinned = (emo != EMO_NEUTRAL);
    voiceHoldUntilMs = 0;
    reactionActive = false;
}

bool hasActiveExplicitEmotion() const {
    if (manualEmotionPinned) return true;
    return voiceHoldUntilMs != 0 && (long)(voiceHoldUntilMs - millis()) > 0;
}
```

```cpp
// Em include/display_hal.h (DisplayHAL::update e FaceMorphEngine::step):
const bool keepExplicitFace = explicitFaceActiveFn && explicitFaceActiveFn();
const FaceEmotion effectiveEmo = (state == STATE_LISTEN && !keepExplicitFace)
                                     ? EMO_CURIOUS
                                     : currentEmotion;
faceMorph.step(state, effectiveEmo, now, keepExplicitFace);
// Usar effectiveEmo também em updateFaceMotion() e drawExpressionDetails() (corrige F-06)!
```

```cpp
// Em src/main.cpp — preservar cor customizada do LED ao falar/ouvir (F-08):
void setRobotState(RobotState newState) {
    currentState = newState;
    displayHal.setState(newState);
    serialPrintf("EVT:STATE=%s\n", stateToString(newState));
}
```

### 2.2. Chirps Aleatórios a cada 2–4 min em `AWAKE` e Suave em `ECO` (`include/personality_manager.h`)

```cpp
void scheduleChirp(uint32_t now) {
    const uint32_t span = (SFX_IDLE_MAX_MS > SFX_IDLE_MIN_MS)
                              ? (SFX_IDLE_MAX_MS - SFX_IDLE_MIN_MS)
                              : 120000UL;
    chirpDue = now + SFX_IDLE_MIN_MS + (esp_random() % (span + 1UL));
}

// Em PersonalityManager::update(PowerStage powerStage, bool blocked):
if (powerStage == PWR_LIGHT_SLEEP) {
    reactionActive = false;
    return; // Silêncio total apenas quando estiver Dormindo (LIGHT_SLEEP)
}
// Em PWR_AWAKE toca com ganho normal (0.55f); em PWR_ECO_SLEEPY toca baixinho (0.22f):
if (!blocked && sfx.idleChirpEnabled() && (int32_t)(now - chirpDue) >= 0) {
    const float gain = (powerStage == PWR_ECO_SLEEPY) ? 0.22f : 0.55f;
    sfx.play(SFX_IDLE_CHIRP, gain);
    scheduleChirp(now);
}
```

### 2.3. Calibração Blindada de 22 bits do Touch Capacitivo `GPIO 1` (`include/touch_sensor.h`)

```cpp
void begin() {
#if ENABLE_TOUCH_SENSOR
    for (int w = 0; w < 6; ++w) {
        (void)touchRead(PIN_TOUCH_HEAD);
        delay(12);
    }
    uint32_t minClean = 0xFFFFFFFFU;
    uint64_t sum = 0;
    int valid = 0;
    for (int i = 0; i < 16; ++i) {
        uint32_t v = touchRead(PIN_TOUCH_HEAD);
        if (v > 100U && v < 2500000U) { // Rejeita saturação de 22 bits (dedo no boot)
            sum += v;
            if (v < minClean) minClean = v;
            valid++;
        }
        delay(10);
    }
    baseline = (valid >= 4) ? (float)(sum / (uint64_t)valid) : 16000.0f;
    calibrated = true;
    serialPrintf("EVT:LOG=Sensor Touch de Carinho (GPIO 1) calibrado (baseline=%.0f)\n", baseline);
#endif
}

// Em TouchHeadSensor::update():
// Se o usuário soltou o dedo após boot, desce baseline rápido; só sobe devagar longe de toque:
const float deltaReq = max(2200.0f, baseline * 0.22f);
const float threshold = min(3900000.0f, baseline + deltaReq);
if ((float)val > threshold) {
    touchHits++;
    if (touchHits >= 2) {
        touchHits = 0;
        lastPetMillis = now;
        triggerPetReaction(true);
    }
} else {
    touchHits = 0;
    if ((float)val < baseline) {
        baseline = 0.80f * baseline + 0.20f * (float)val;
    } else if ((float)val < baseline + deltaReq * 0.35f) {
        baseline = 0.997f * baseline + 0.003f * (float)val;
    }
}
```

---

## Etapa 3 — Ferramentas (`ToolsController`), Mesh Assíncrono e Blindagem TLS/Serial (Firmware)

1. **Cancelar Timer por voz (`include/tools_controller.h`):** aceitar `acao="cancelar"` ou `segundos <= 0` chamando `cancelActiveTimer()`.
2. **Confirmar/Cancelar/Limpar Memória por voz no Gemini Live (`include/voice_manager.h`, `include/tools_controller.h`):** adicionar parâmetro `acao` (`"propor" | "confirmar" | "cancelar" | "limpar"`) em `salvar_memoria_usuario`.
3. **Registrar `abrir_portal_wifi`** em `populateToolsSchema()` e `executeToolCall()`, completar `buildLiveSystemPrompt()` com todas as 19 tools + apelidos PT-BR das 50 faces, e normalizar UTF-8 em `stringToEmotion()` + `OfflineCommandEngine`.
4. **Mesh sem bloquear `loop()` e sem auto-disparo (`include/mesh_manager.h`, `include/gemini_brain.h`):**
   - Mover `WiFiClientSecure` para instância local protegida por `gTlsNetMux` e `PsramJsonAllocator`.
   - Executar `askShortDialog` via worker assíncrono (`AiJobQueue`), não auto-agendar `target == "*"` no próprio iniciador quando houver peers e falar `reply` sem `"Recado de <próprio nome>:"`.
   - Incluir todos os campos relevantes no HMAC `extractSigBody()`.
5. **Serial & Telemetria thread-safe:** trocar `Serial.print*` remanescentes em tasks por `serialPrintf`/`serialWriteLine`, usar `requestTelemetryPacket()` fora de `loop()` e remover `containsKey` deprecated em `wifi_api_server.h`.

---

## Etapa 4 — Bancada Python 100% Roteada ao ESP32, Sono Intacto, Mesh e Câmeras (`app/`)

### 4.1. Desativar Mic/SFX/TTS Locais do PC por Padrão e Rotear Botões ao ESP32 (`app/main_window.py`, `app/face_canvas.py`, `app/ui/stage_panel.py`)

```python
# Em app/main_window.py:
# 1) Não iniciar MicrophoneListener do PC automaticamente a menos que CIBORGUE_AUDIO_INPUT == "pc":
pc_mic_enabled = str(os.getenv("CIBORGUE_AUDIO_INPUT", "device") or "device").strip().lower() == "pc"
if self.mic_listener and pc_mic_enabled:
    self.mic_listener.start()

# 2) Botão "Ouvir Agora" aciona o INMP441 do ESP32-S3:
def on_trigger_listen_now(self):
    if self._using_device_audio():
        self.serial_bridge.send_cmd("CMD:LISTEN")
        self.append_log("<b>[ESP32 INMP441]</b> Escuta ativada no robô.", category="Conversa")
    elif self.mic_listener is not None:
        self.mic_listener.trigger_push_to_talk()

# 3) "Testar Voz" e "Voz:" comandam o ESP32-S3:
on_test_voice=lambda: self.on_say_requested(
    "Oi! Teste de voz direto pelo alto-falante do Ciborgue.",
    origin="pc",
),

def on_voice_changed(self, idx: int):
    voice_code = self.stage_panel.cmb_voice.itemData(idx) or "Puck"
    self.tts_manager.selected_voice = voice_code
    if not str(voice_code).startswith("Edge-"):
        self.serial_bridge.send_cmd(f"CMD:TTS_VOICE={voice_code}")
```

```python
# Em app/face_canvas.py — bloquear SFX locais no PC quando o áudio é do ESP32:
def _maybe_play_pc_sfx(self, sound_name: str):
    out_mode = str(os.getenv("CIBORGUE_AUDIO_OUTPUT", "device") or "device").strip().lower()
    if out_mode != "pc" and self.telemetry.get("sfx_physical", True):
        return
    if self.telemetry.get("sfx_mute", False):
        return
    vol = max(0.0, min(1.0, float(self.telemetry.get("sfx_vol", 75)) / 100.0))
    play_sfx_async(sound_name, volume=vol)
```

### 4.2. Não Acordar o ESP32 na Conexão Wi-Fi/USB, Tratar `HTTP 401` e Filtrar COM Bluetooth (`app/serial_bridge.py`, `src/main.cpp`)

```python
# Em app/serial_bridge.py:
# 1) Remover POST /api/command {"cmd": "TTS:DONE"} na descoberta Wi-Fi (mantém Sono Conectado intacto!).
# 2) Detectar HTTP 401 em /api/status e alertar no badge/toast + campo DEVICE_TOKEN em SystemPage.
# 3) Filtrar portas virtuais Bluetooth em find_esp32_serial_port():
def find_esp32_serial_port() -> str | None:
    ports = serial.tools.list_ports.comports()
    usb_vids = {0x303A, 0x1A86, 0x10C4, 0x0403}
    for p in ports:
        desc = f"{p.description or ''} {p.hwid or ''}".lower()
        if "bluetooth" in desc or "bthmodem" in desc:
            continue
        if getattr(p, "vid", None) in usb_vids or any(
            k in desc for k in ("cp210", "ch340", "ch343", "jtag", "esp32", "usb serial")
        ):
            return p.device
    return None
```

### 4.3. Corrigir Diálogo Multi-Ciborgue (`app/mesh_manager.py`), Câmeras (`app/camera_bridge.py`), Cofre Atômico (`app/secure_store.py`) e Bateria `-1%` (`app/pc_controller.py`)
1. **Mesh (`app/mesh_manager.py`):** Quando houver ESP32 conectado, enviar `start_dialog` apenas via `POST /api/mesh` (sem duplicar UDP `from="bancada-pc"`), responder `HELLO` + heartbeat 15s, processar `DIALOG_TURN`/`EMOTION_CHAIN`/`CHOREO`/`SQUAD_SYNC` e sortear `choice` no Pedra-Papel-Tesoura.
2. **Câmeras & Cofre (`app/camera_bridge.py`, `app/secure_store.py`):** Herdar `password`, `resolved_url` e `rtsp_transport` antes de qualquer probe (e rodar probe em thread secundária), só abrir overlay do Sentinela quando detectar movimento real (`score >= threshold`) e gravar `SecureLocalStore` atomicamente com `RLock` + `.tmp` + `os.replace`.
3. **PC & Widgets (`app/pc_controller.py`, `app/widgets_overlay.py`, `app/ui/`):** Trocar `c_byte` por `c_ubyte` em `SYSTEM_POWER_STATUS` (fim do `"bateria em -1%"`), aceitar `hum`/`feels` e `action`/`param` nos cards, limpar `_entries` em `OpsPage.clear_logs()`, e adicionar controles de `Chirps`, `Dormir/Acordar`, `Excluir Tarefa` e `Ativar/Pausar Alarme`.

---

## Plano de Verificação Pós-Aplicação

1. **Testes Automatizados:**
   - `& ".\.venv\Scripts\python.exe" -m pytest -q` (incluindo novos testes para `W-01..W-14`).
   - `Set-Location ciborgue-app; & npm.cmd run type-check; & npm.cmd test` (sem gerar APK).
2. **Build & Gravação na `COM5`:**
   - `& ".\.venv\Scripts\python.exe" -m platformio run --target upload --upload-port COM5`.
3. **Checklist Real nos 10 Pontos na Placa (`COM5` + HTTP + Bancada):**
   - Repouso em `NEUTRAL` ouvindo `"Ciborgue"` sem mic/SFX do PC interferindo.
   - Chamar `"Ciborgue"` (com pergunta direta e com pausa) -> rosto `Curious` sem cortar início da fala e sem pular para `THINK` antes da pergunta.
   - Pedir face por voz (`"mostra a língua"`) -> mantém a face visível por 20s (inclusive durante os 8s de escuta) e depois volta a `NEUTRAL`.
   - Pedir `"Ciborgue, vai dormir"` por voz -> fala `"Boa noite"`, fecha sessão sem abrir 8s e **permanece dormindo** (`SLEEPY`, brilho `20`, LED apagado, Wi-Fi online), inclusive ao abrir a bancada no PC!
   - Chirps aleatórios tocando entre 2–4 min em `AWAKE`/`ECO` e mudos em `LIGHT_SLEEP`.
   - Toque no `GPIO 1` acordado e dormindo (sem saturar baseline acima de 22 bits).
