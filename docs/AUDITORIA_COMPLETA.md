# Auditoria Completa — Ciborgue ESP32-S3 (Firmware C++ + Bancada Python)

**Data:** 09/12/2026  
**Escopo:** `src/main.cpp`, `include/*.h`, `ciborgue.py`, `app/*.py`, `app/ui/**/*.py`  
**Modo:** Somente leitura (nenhum arquivo de código-fonte foi alterado nesta auditoria).

---

## Mapa de Conformidade com os 10 Pilares do Ciborgue

| # | Requisito Principal | Status Atual | Achados Principais |
| :- | :--- | :--- | :--- |
| **1** | Ouvir o tempo todo em repouso (`NEUTRAL`) até ouvir `"Ciborgue"` | **Parcial / Com corridas** | **F-01** (`prerollBuf` sem mutex Core 0 vs Core 1), **F-02** (`wakeRing` não limpa pós-SFX e `VoiceMicTask` prio 2 trava `AnimTask` por 88 ms), **F-03** (`PomodoroManager` prende face em `EMO_WINK`), **W-01** (mic do PC liga sozinho e compete com o `INMP441`) |
| **2** | Escutou `"Ciborgue"` -> muda a face (`Curious`) e começa a ouvir | **Com bugs críticos** | **F-04** (`SFX_WAKE` ativa `isInEchoGuard(320)`, corta ~535 ms da pergunta e chama `micRing.clear()` apagando o preroll!), **F-05** (`micLastVoiceMs` pré-TLS joga em `STATE_THINK` antes do usuário falar!), **F-06** (`DisplayHAL` vaza óculos/partículas `Zzz` sobre `EMO_CURIOUS`) |
| **3** | Responde e executa tarefas | **Com falhas em tools** | **F-07** (impossível cancelar Timer por voz; `salvar_memoria_usuario` em loop sem confirmação no Live; `toolAbrirPortalWifi` órfã), **F-08** (`setRobotState` apaga cor customizada de LED ao falar!) |
| **4** | Parou de falar -> escuta por 8s (`Curious`) e volta a `NEUTRAL` | **Com deadlock em mudo** | **F-09** (deadlock infinito na sessão Live se `sfx_mute=true` ou `sfx_vol=0`), **F-10** (jitter > 1,6s corta fala no meio para `STATE_LISTEN`) |
| **5** | Dorme mantendo Wi-Fi, microfone e alto-falante ativos | **Com corrida ao dormir por voz e Wi-Fi** | **F-11** (dizer `"Ciborgue, vai dormir"` entra em `SLEEPY`, mas a resposta `"Boa noite!"` chama `notifyUserActivity()` em `LivePlayTask` e **acorda o robô na hora**!), **W-05** (bancada envia `TTS:DONE` ao conectar via Wi-Fi e **acorda o robô do sono**!) |
| **6** | Faz chirps aleatórios de vez em quando | **Quase 100% inoperante** | **F-12** (`SFX_IDLE_MIN_MS`/`MAX_MS` são macros mortas; `scheduleChirp` agenda **8 min**, mas o robô entra em `PWR_ECO_SLEEPY` aos **5 min** e cancela os chirps! Além disso `sfx_idle` estava `false` na NVS e sem botão na bancada) |
| **7** | Interage com outros Ciborgues na rede (Mesh UDP 4211) | **Diálogo morre no Turno 1 + risco de crash TLS** | **F-13** (`askShortDialog` bloqueia `loop()` por 11–22s e compartilha `GeminiBrain::tlsClient` sem mutex com `AiWorkerTask`), **F-14** (`target="*"` auto-dispara no remetente e diz `"Recado de <PRÓPRIO NOME>"`), **W-09** (bancada envia UDP + HTTP com mesmo `msg_id`, matando o diálogo no turno 1!) |
| **8** | Muda face conforme pedido (50 faces) | **Coberta nos 8s e apagada em 5s** | **F-15** (`STATE_LISTEN` pós-fala força `EMO_CURIOUS` por 8s escondendo a face pedida, e `PersonalityManager` reseta para `EMO_NEUTRAL` 5s depois), **F-16** (36 faces ausentes no `OfflineCommandEngine` + bug UTF-8 em `stringToEmotion`) |
| **9** | Executa tarefas perfeitamente (Timer, Alarme, Pomodoro, PC, Câmera) | **Com falhas pontuais** | **F-18** (Timer vencendo durante Live perde fala e força `STATE_IDLE`), **W-11** (editar câmera congela GUI 90s e apaga senha!), **W-14** (`bateria em -1%` em PC desktop + chaves erradas em `WEATHER`/`PC_CONTROL`) |
| **10** | Carinho no pino `GPIO 1`, dormindo ou acordado | **Calibração pode matar o sensor** | **F-17** (`baseline=3472828` no boot gera `threshold=4.931.415` > máximo físico de 22 bits `4.194.303` do ESP32-S3, matando o touch; e em `15280` exige `+55%`, absorvendo toque leve sob carcaça 3D) |

---

## Parte I — Bugs e Falhas no Firmware C++ (`src/` e `include/`)

### F-01 [ALTO] — Data Race sem mutex em `prerollBuf` entre Core 0 e Core 1
- **Local:** `include/voice_manager.h:464-501`, `1572` (`MicCaptureTask`, Core 0) e `1654` (`VoiceMicTask`, Core 1).
- **Causa:** `pushPrerollChunk()` escreve a cada 20 ms em `prerollBuf`, `prerollWriteIdx` e `prerollFilled` no Core 0 sem mutex, enquanto `copyPrerollToMicRing()` lê e zera esses mesmos campos no Core 1 **antes** de `micStreamActive = true` ser ativado.
- **Sugestão:** Proteger `prerollBuf` com `SemaphoreHandle_t prerollMux` e pausar/ativar `micStreamActive` antes de copiar o preroll.

### F-02 [ALTO] — `wakeRing` costura áudio pré/pós-SFX, acumula backlog em TLS e `VoiceMicTask` congela `AnimTask` por 88 ms
- **Local:** `include/voice_manager.h:1544-1555`, `1580-1588`, `1640-1668`, `1715`.
- **Causa:**
  1. Quando `blocked` transita de `true -> false` após SFX/TTS, `wakeRing` e `wakeEngine` não são resetados, misturando amostras antigas com novas na janela contínua de 1,0 s.
  2. Se `VoiceTtsTask` ou `AiWorkerTask` ocuparem o Core 1 em handshake TLS (~1,2 s), `wakeRing` (capacidade 5 s) acumula vários slices velhos.
  3. `VoiceMicTask` tem prioridade `2` no Core 1, preemptando `AnimTask` (prioridade `1`) por **88 ms inteiros** 4 vezes por segundo.
- **Sugestão:** Limpar `wakeRing` + sinalizar `wakeResetRequested = true` ao sair de `blocked`, descartar slices antigos quando `wakeRing.available() > SLICE_SAMPLES * 2` e baixar `VoiceMicTask` para prioridade `1`.

### F-03 [MÉDIO] — `PomodoroManager` e `MeshManager` deixam `currentEmotion` presa fora de `EMO_NEUTRAL`
- **Local:** `include/pomodoro_manager.h:124-125, 142-143`; `include/mesh_manager.h:312`.
- **Causa:** `PomodoroManager` atribui `currentEmotion = EMO_WINK; display.setEmotion(EMO_WINK);` diretamente sem chamar `setRobotEmotion()`, então `personalityManager.trackReaction()` nunca agenda o retorno a `EMO_NEUTRAL`. Em `MeshManager::executeEmotionChain()`, se o robô estiver em `ECO`/`LIGHT_SLEEP`, `trackReaction` recebe `awake=false` e nunca restaura a face.
- **Sugestão:** Usar sempre `setRobotEmotion(...)` e restaurar `EMO_SLEEPY` (se dormindo) ou chamar `notifyUserActivity()`.

### F-04 [CRÍTICO] — `SFX_WAKE` + `audio.isInEchoGuard(320)` corta ~535 ms da pergunta e `micRing.clear()` apaga o preroll!
- **Local:** `include/voice_manager.h:1138`, `1351-1375`, `1521-1524`, `include/audio_hal.h:103, 113-117`.
- **Causa:**
  1. Ao detectar `"Ciborgue"`, `runLiveSession()` chama `sfx.play(SFX_WAKE, 0.55f)`. O `SfxTask` ocupa o I2S TX por ~215 ms e ao terminar marca `txEndedAtMs = millis()`, mantendo `audio.isInEchoGuard(320) == true` por mais 320 ms (**~535 ms no total**).
  2. Durante esses 535 ms, `MicCaptureTask` (`linha 1522`) vê `pauseNow == true` e **descarta meio segundo da fala do usuário** logo após `"Ciborgue"`!
  3. Pior: na linha `1351` de `runLiveSession()`:
     ```cpp
     if (ttsSpeaking || livePlayActive || liveRing.available() > 0 || audio.isInEchoGuard(320)) {
         ...
         } else {
             micRing.clear();
             micHeardSpeechInTurn = false;
         }
     ```
     Qualquer SFX curto (inclusive `SFX_WAKE`, `setRobotEmotion`, `SFX_ALERT`, etc.) aciona `audio.isInEchoGuard(320)` e **apaga todo o `micRing` (700 ms de preroll + áudio capturado)**!
- **Sugestão:** Separar o guard de eco de **fala longa (`lastSpeechTxEndMs` para TTS/LivePlay)** do guard de SFX curto, para que `SFX_WAKE` nunca execute `micRing.clear()` nem descarte a pergunta em andamento.

### F-05 [CRÍTICO] — `micLastVoiceMs` antes do handshake TLS joga o robô em `STATE_THINK` antes do usuário falar!
- **Local:** `include/voice_manager.h:1655-1656` e `1411-1443`.
- **Causa:** `micLastVoiceMs = millis()` e `micHeardSpeechInTurn = true` são gravados **antes** de `liveClient.connect()`, que leva ~1.300–2.000 ms no handshake TLS/WebSocket. Se o usuário falou `"Ciborgue"` e esperou o rosto `Curious` para perguntar, na 1ª iteração após conectar `silenceMs` já é `>= 1100 ms`: o robô muda na hora para `STATE_THINK` (`"Pensando..."`) e logo em seguida (`>= 2200 ms`) envia `sendAudioStreamEnd()` só com a palavra `"Ciborgue"`!
- **Sugestão:** Distinguir fala contínua (`"Ciborgue, que horas são?"` detectada durante o handshake TLS) de pausa pós-wake (`"Ciborgue"` -> espera): se não houve novos frames de voz durante o handshake TLS, iniciar `micHeardSpeechInTurn = false` e `lastActivityMs = millis()` ao conectar, mantendo o rosto `Curious` (`STATE_LISTEN`) aberto aguardando a pergunta!

### F-06 [MÉDIO] — `DisplayHAL::update()` desenha óculos/auréola/partículas `Zzz` em cima da face `Curious` em `STATE_LISTEN`
- **Local:** `include/display_hal.h:149, 1837, 1883, 1908, 1951`.
- **Causa:** `FaceMorphEngine::step()` converte `STATE_LISTEN -> EMO_CURIOUS`, mas `DisplayHAL::update()` (`linha 1837`) passa `currentEmotion` crua para `updateFaceMotion()` e `drawExpressionDetails()`, desenhando partículas `Zzz` ou acessórios da emoção anterior sobre os olhos `Curious` (além de não fechar cards temporários ao ouvir `"Ciborgue"`).
- **Sugestão:** Calcular `effectiveEmotion` centralizado em `DisplayHAL::update()` (respeitando `explicitEmotionUntilMs` quando houver face pedida pelo usuário, e `EMO_CURIOUS` caso contrário) e chamar `display.dismissOverlay()` ao acordar por wake word.

### F-07 [ALTO] — Ferramentas quebradas ou incompletas em `ToolsController` / Gemini Live
- **Local:** `include/tools_controller.h:26, 169-194, 472-481, 643, 689-703`, `include/voice_manager.h:910-920, 1254-1259`.
- **Falhas:**
  1. **Cancelar Timer impossível por voz:** `cancelActiveTimer()` nunca é chamada; `if (segundos <= 0) segundos = 5;` cria um timer de 5s em vez de cancelar!
  2. **Confirmar/limpar Memória impossível por voz no Gemini Live:** `voice_manager.h:1254` chama sempre `memory.proposeConversationMemory(fact)`, ignorando confirmação/cancelamento/limpeza.
  3. **`toolAbrirPortalWifi` órfã:** implementada na linha 472, mas ausente de `executeToolCall()` e `populateToolsSchema()`.
  4. **`buildLiveSystemPrompt` omite 10 das 18 ferramentas** e não lista os apelidos em PT-BR das 50 faces.

### F-08 [ALTO] — `setRobotState()` apaga imediatamente qualquer cor de LED pedida pelo usuário ou carinho
- **Local:** `src/main.cpp:185-192` vs `include/led_controller.h:130`.
- **Causa:** `if (newState != STATE_CUSTOM && newState != STATE_IDLE) ledController.setStateMode();` destrói o modo customizado assim que o robô entra em `STATE_SPEAK` para confirmar `"Mudei o LED para vermelho!"`.
- **Sugestão:** Remover `ledController.setStateMode()` de `setRobotState()` (pois `LedController::update()` já prioriza a animação de `LISTEN`/`THINK`/`SPEAK`/`ALERT` temporariamente e restaura a cor escolhida ao voltar para `STATE_IDLE`).

### F-09 [CRÍTICO] — Deadlock infinito da sessão Gemini Live quando Mudo (`sfx_mute`) ou Volume `0`
- **Local:** `include/voice_manager.h:1017, 1194, 1351`.
- **Causa:** `extractAndStripInlineAudio` preenche `liveRing`, mas `livePlayTaskLoop` dá `continue` sem esvaziar `liveRing` quando `nvs.isSfxMuted() || nvs.getSfxVolume() == 0`. `runLiveSession` vê `liveRing.available() > 0`, reseta `lastActivityMs = millis()` e fica preso em loop infinito sem voltar a ouvir!
- **Sugestão:** Quando mudo ou volume 0, drenar/limpar `liveRing.clear()` em `livePlayTaskLoop` e transitar para `STATE_LISTEN` assim que `liveTurnEnded` chegar.

### F-10 [MÉDIO] — Jitter de rede > 1,6s corta fala longa prematuramente para `STATE_LISTEN`
- **Local:** `include/voice_manager.h:1072-1074, 1086-1089`.
- **Sugestão:** Só mudar `STATE_SPEAK -> STATE_LISTEN` ao esvaziar `liveRing` se `liveTurnEnded == true` (ou timeout maior de 3,5 s).

### F-11 [CRÍTICO] — Dizer `"Ciborgue, vai dormir"` por voz ACORDA o robô imediatamente ao falar `"Boa noite"`!
- **Local:** `include/tools_controller.h:454-465`, `include/voice_manager.h:693, 1036`, `include/power_manager.h:134-148`.
- **Causa:** A tool `modo_sono("dormir")` coloca o robô em `PWR_LIGHT_SLEEP` + `EMO_SLEEPY` + brilho `20` + LED apagado. ~300 ms depois, quando o áudio `"Boa noite!"` começa a tocar, `LivePlayTask` (`linha 1036`) e `VoiceTtsTask` (`linha 693`) chamam `notifyUserActivity()` -> **`powerManager.registerActivity()`**, que **acorda o robô imediatamente** (`PWR_AWAKE`, brilho `255`, `EMO_NEUTRAL`) e ainda abre mais 8 segundos de `STATE_LISTEN` (`Curious`)!
- **Sugestão:**
  1. Remover `notifyUserActivity()` de `LivePlayTask` e `synthesizeAndSpeak` (a própria voz do robô não é atividade humana!).
  2. Quando `modo_sono("dormir" | "eco")` for chamada durante uma sessão Live, marcar `sleepRequestedAfterTurn = true`: deixar o robô terminar de falar `"Boa noite!"`, **encerrar a sessão Live imediatamente sem janela de 8s**, e aplicar o `enterLightSleep()` / `enterEcoMode()` logo ao fechar a sessão!

### F-12 [CRÍTICO] — Chirps ociosos quase nunca tocam (agendados em 8 min vs Modo Eco em 5 min + macros mortas)
- **Local:** `include/config.h:85, 89-90`, `include/personality_manager.h:58-83, 306-311, 331-354`.
- **Causa:** `SFX_IDLE_MIN_MS` (2 min) e `SFX_IDLE_MAX_MS` (4 min) nunca são usados. `PersonalityManager::scheduleChirp()` agenda **8 minutos (`480.000 ms`)** em ~90–100% das vezes, mas aos **5 minutos (`300.000 ms`)** `PowerManager` entra em `PWR_ECO_SLEEPY`, fazendo `PersonalityManager::update()` dar `return` antes de qualquer chirp tocar!
- **Sugestão (alinhada com usuário):** Agendar chirps aleatórios entre **`SFX_IDLE_MIN_MS` (2 min) e `SFX_IDLE_MAX_MS` (4 min)**, tocar normalmente em `PWR_AWAKE` (`gain=0.55f`) e **baixinho no Modo Eco (`PWR_ECO_SLEEPY`, `gain=0.22f`)**, ficando **100% em silêncio apenas em `PWR_LIGHT_SLEEP` (Dormindo)**.

### F-13 [CRÍTICO] — Diálogo Mesh bloqueia `loop()` por até 22s e corrompe `GeminiBrain::tlsClient`
- **Local:** `src/main.cpp:908-910, 990`, `include/mesh_manager.h:717-743`, `include/gemini_brain.h:33, 89-114`.
- **Causa:** `meshManager.update()` chama `geminiBrain.askShortDialog()` de forma síncrona na `loopTask` e reutiliza `GeminiBrain::tlsClient` sem mutex em paralelo com `AiWorkerTask`.
- **Sugestão:** Usar `WiFiClientSecure` local por requisição + mutex `gTlsNetMux` e executar `askShortDialog` de forma assíncrona no `AiWorkerTask`.

### F-14 [ALTO] — Diálogo Mesh com `target="*"` dispara no próprio remetente e anuncia `"Recado de <PRÓPRIO NOME>"`
- **Local:** `include/mesh_manager.h:639-647, 730-732`, `include/voice_manager.h:1727`.
- **Sugestão:** Não agendar `pendingDialog` local ao iniciar diálogo para `"*"` quando há peers na rede, falar `reply` diretamente sem prefixo `"Recado de <meu nome>:"`, e enfileirar fala pendente se `liveSessionActive` estiver terminando.

### F-15 [ALTO] — Face pedida por voz é coberta por `Curious` durante os 8s e apagada 5s depois
- **Local:** `include/display_hal.h:149, 1837`, `include/personality_manager.h:276-280, 320-326`, `include/tools_controller.h:118-135`.
- **Sugestão (alinhada com usuário):**
  - Quando a face vier **por voz (`toolMudarExpressao`)**: gravar `voiceEmotionHoldUntilMs = millis() + 20000UL` (20 segundos). Durante esses 20s, **não** sobrescrever com `EMO_CURIOUS` nos 8s pós-fala (o microfone continua ouvindo normalmente!) e **não** resetar em 5s no `PersonalityManager`; após 20s, voltar suavemente para `EMO_NEUTRAL`.
  - Quando a face vier **manualmente do app/bancada (`CMD:EMOTION=` / `/api/emotion`)**: marcar `manualEmotionPinned = true`, mantendo-a fixa até novo comando de face ou até entrar no Modo Eco / Dormir!

### F-16 [MÉDIO] — `OfflineCommandEngine` só conhece 14 das 50 faces e `stringToEmotion` falha com acentos maiúsculos UTF-8
- **Local:** `include/offline_engine.h:424-439`, `include/robot_types.h:239-270`.
- **Sugestão:** Normalizar acentos UTF-8 (`Á/É/Í/Ó/Ú/Â/Ê/Ô/Ã/Õ/Ç` maiúsculos e minúsculos) no início de `stringToEmotion()` e delegar `OfflineCommandEngine` para `stringToEmotion()` cobrindo todas as 50 faces.

### F-17 [CRÍTICO] — Calibração do Touch `GPIO 1` pode ultrapassar o limite físico de 22 bits (`4.194.303`) do ESP32-S3
- **Local:** `include/touch_sensor.h:45-65, 100-135`.
- **Causa:** Se o pad for tocado/saturado no boot (`baseline = 3.472.828`), `threshold = baseline * 1.42 = 4.931.415 > 4.194.303`, tornando matematicamente impossível detectar toque! E com `baseline = 15280`, `+8500` (`+55%`) é duro demais sob carcaça plástica, fazendo o filtro lento absorver o dedo no `baseline`.
- **Sugestão:** Descartar leituras de aquecimento/saturadas (`>= 3.000.000`) no boot, adaptar rápido para baixo quando `val < baseline` (`0.80 / 0.20`), congelar adaptação para cima durante variação de toque e usar `threshold = min(4000000.0f, baseline + max(2200.0f, baseline * 0.22f))`.

### F-18 [ALTO] — Race conditions em `Serial` (>120 prints sem `SerialGuard`), OOM com 2 TLS simultâneos e Timer cortando sessão Live
- **Local:** `src/main.cpp`, `include/voice_manager.h`, `include/gemini_brain.h`, `include/wifi_api_server.h:369-371`.
- **Sugestão:** Unificar `serialPrintf`/`serialWriteLine`, substituir `sendTelemetryPacket()` cross-task por `requestTelemetryPacket()`, proteger conexões TLS com `gTlsNetMux` + `PsramJsonAllocator`, remover `containsKey` deprecated e não forçar `STATE_IDLE` no fim do alerta de timer se `voiceManager.isListening()` estiver ativo.

---

## Parte II — Bugs e Falhas na Bancada Python (`ciborgue.py` e `app/`)

### W-01 [CRÍTICO] — `MicrophoneListener` do PC liga sozinho, compete com o `INMP441`, ouve a voz do ESP32 e aciona o PC no botão `"Ouvir Agora"`
- **Local:** `app/main_window.py:98-109, 116-117, 172-175, 470-473`, `app/mic_listener.py:85-235`.
- **Sugestão (alinhada com usuário):** Desativar `MicrophoneListener` do PC por padrão (`CIBORGUE_AUDIO_INPUT=device`), fazer `"Ouvir Agora"` enviar `CMD:LISTEN` ao ESP32-S3 e remover o modelo inexistente `gemini-3.5-flash-lite` do fallback.

### W-02 [CRÍTICO] — `"Testar Voz"` e seletor `"Voz:"` atuam no PC em vez do ESP32-S3
- **Local:** `app/main_window.py:241-243, 458-461`, `app/ui/stage_panel.py:230-241`.
- **Sugestão:** Fazer `"Testar Voz"` chamar `self.on_say_requested(..., origin="pc")` (enviando `CMD:SAY=` ao ESP32), enviar `CMD:TTS_VOICE=<voz>` ao trocar a voz e sincronizar `cmb_voice` com `telemetry["tts_voice"]`.

### W-03 [CRÍTICO] — `play_sfx_async` toca SFX duplicados nas caixas do PC para as 12 emoções principais e `THINK`
- **Local:** `app/face_canvas.py:150-162, 493-539`, `app/main_window.py:490-491`, `app/sfx.py:84-96`.
- **Sugestão:** Desativar SFX locais do PC por padrão quando `CIBORGUE_AUDIO_OUTPUT != "pc"` (ou `sfx_physical=True` / `sfx_mute=True`) e serializar `sd.RawOutputStream` com lock.

### W-04 [ALTO] — `FaceCanvas296x240` ignora `STATE=SPEAK` quando quem fala é o ESP32-S3 e `CMD:SAY=` não sanitiza `\n`
- **Local:** `app/main_window.py:486-489, 528, 551-553`, `app/face_canvas.py:660-673`, `app/audio_tts.py:66, 160`.
- **Sugestão:** Permitir `state = "SPEAK"` no simulador da bancada durante `tts_speaking=True` do ESP32 (com animação labial cadenciada), sanitizar `" ".join(clean.split())[:320]` em `CMD:SAY=` e suportar PCM cru sem header RIFF em `audio_tts.py`.

### W-05 [CRÍTICO] — Bancada ACORDA o ESP32-S3 sozinha do Sono Conectado ao conectar via Wi-Fi ou USB
- **Local:** `app/serial_bridge.py:420-433, 466-470`, `src/main.cpp:362`.
- **Causa:** Na descoberta Wi-Fi, a linha `468` envia `POST /api/command {"cmd": "TTS:DONE"}`, que chama `power.registerActivity()` no firmware e **acorda o robô do `LIGHT_SLEEP` / `ECO`**! E na conexão USB reenvia `CFG:KEY=`/`CFG:CITY=` toda vez, também acordando o robô e desgastando a NVS.
- **Sugestão:** Remover o `POST {"cmd": "TTS:DONE"}` da descoberta Wi-Fi, não reenviar `CFG:KEY=` se o ESP32 já reportar `has_key=True` e isentar `CMD:GET_TOKEN` / `PING` de `powerManager.registerActivity()` no firmware!

### W-06 [CRÍTICO] — Falha silenciosa de `HTTP 401` (`DEVICE_TOKEN`) no modo Wi-Fi
- **Local:** `app/serial_bridge.py:479-485`, `app/ui/pages/system_page.py:159-201`.
- **Causa:** Se o token não bater (`HTTP 401`), a bancada exibe `"Wi-Fi 192.168.x.x (Sem Fio)"` como conectada, mas 100% dos comandos falham em silêncio.
- **Sugestão:** Detectar `401/403`, alertar claramente no badge/toast e adicionar campo `DEVICE_TOKEN` em `SystemPage`.

### W-07 [ALTO] — `requests.Session` sem lock, portas COM Bluetooth bloqueando fallback Wi-Fi e `say_requested` duplicado no chat Wi-Fi
- **Local:** `app/serial_bridge.py:33-41, 115, 169-170, 236-261, 385-393`.
- **Sugestão:** Adicionar `http_lock`, filtrar portas Bluetooth/exigir VID:PID USB (`303A`, `1A86`, `10C4`, `0403`), checar `if self.ser and self.ser.is_open:` em `_send_latest_lipsync` e deduplicar `last_wifi_reply` + destravar `THINK -> IDLE` em erro.

### W-08 [MÉDIO] — Falta de controles/status de Sono Conectado (`CMD:SLEEP`/`CMD:WAKE`) e Chirps (`CMD:IDLE_SFX=`) na UI da Bancada
- **Local:** `app/serial_bridge.py:502-632`, `app/ui/stage_panel.py`, `app/main_window.py:542-588`.
- **Sugestão:** Tratar `EVT:SLEEP=` / `EVT:NET=`, exibir `Sono Conectado` / `Modo Eco` no badge superior e adicionar botões rápidos de `Dormir/Acordar` e toggle `Chirps` na bancada.

### W-09 [CRÍTICO] — Diálogo Multi-Ciborgue morre sempre no Turno 1 quando iniciado pela Bancada
- **Local:** `app/mesh_manager.py:348-353` vs `include/mesh_manager.h:477, 562, 739`.
- **Causa:** A bancada dispara UDP `DIALOG_TURN` (`from="bancada-pc"`, `msg_id=X`) **e** `POST /api/mesh` (`msg_id=X`). O UDP chega primeiro, faz o ESP32 deduplicar o HTTP e responder o Turno 2 para `to="bancada-pc"`, que os outros ESP32s ignoram e a bancada descarta!
- **Sugestão:** Quando houver ESP32 conectado, iniciar o diálogo exclusivamente via `/api/mesh` (para que os Ciborgues físicos conversem entre seus `esp-xxxxxx`), além de responder `HELLO`, tratar `DIALOG_TURN`/`EMOTION_CHAIN`/`CHOREO`/`SQUAD_SYNC` na bancada e sortear `choice` real no Pedra-Papel-Tesoura (`W-10`).

### W-11 [CRÍTICO] — Editar câmera salva congela a GUI por até 90s e APAGA a senha salva!
- **Local:** `app/camera_bridge.py:540-567`, `app/ui/pages/cameras_page.py:292-301`, `app/secure_store.py:108-125`.
- **Causa:** `upsert_camera` roda `probe_camera_protocol` na thread da GUI com `password=""` **antes** de restaurar a senha existente do cofre na linha `565`, falhando o probe e zerando `resolved_url`!
- **Sugestão:** Herdar `password`, `resolved_url` e `rtsp_transport` da câmera existente antes de qualquer probe, rodar probe apenas em background thread se IP/usuário/senha/URL mudarem, corrigir Sentinela abrindo overlay sem movimento (`W-12`) e tornar `SecureLocalStore.save` atômico com `RLock` + `.tmp` + `os.replace` (`W-13`).

### W-14 [ALTO] — `"bateria em -1%"` em PC Desktop, cards `WEATHER`/`PC_CONTROL` com chaves erradas e bugs de UI
- **Local:** `app/pc_controller.py:38-46, 89-92, 244-252`, `app/widgets_overlay.py:558-559, 822-823`, `ciborgue.py:10-15`, `app/ui/pages/ops_page.py:102-119`, `app/ui/pages/assistant_page.py:264, 298`.
- **Sugestão:** Usar `ctypes.c_ubyte` em `SYSTEM_POWER_STATUS`, aceitar `hum`/`feels` e `action`/`param` nos widgets, proteger `kill_process`, remover flicker de `WindowStaysOnTopHint` em `ciborgue.py`, limpar `_entries` em `OpsPage.clear_logs()` e adicionar botões de excluir tarefa (`CMD:TASK_DEL=`) e ativar/pausar alarme (`CMD:ALARM_TOGGLE=`).
