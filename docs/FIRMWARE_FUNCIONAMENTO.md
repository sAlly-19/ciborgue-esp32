# Ciborgue ESP32-S3 — funcionamento do firmware e registro das alterações

**Data:** 11 de dezembro de 2026

**Alvo:** ESP32-S3 N16R8, firmware Arduino compilado com PlatformIO.

O mapa cobre as funcionalidades do firmware e suas integrações. As mudanças recentes incluem o fluxo de voz e a proteção das conexões do Gemini e da Bancada Windows. O aplicativo Android continua usando o protocolo anterior e perde acesso à API LAN do firmware novo até receber suporte ao HTTPS.

## Visão geral

```mermaid
flowchart TD
    BOOT["Boot · diagnóstico e configuração NVS"] --> REC{"Modo seguro?"}
    REC -->|Sim| SAFE["Serial · tela · configuração · HTTPS de diagnóstico"]
    SAFE -->|CMD:SAFE_EXIT pela Serial| BOOT
    REC -->|Não| INIT["Inicializa drivers, tarefas e serviços"]
    INIT --> LOOP["Loop Arduino · entradas, agenda e manutenção"]
    INIT --> ANIM["Tarefa de animação"]
    INIT --> VOZ["Tarefas de captura, voz e reprodução"]
    INIT --> PROFILES["Até cinco perfis Wi-Fi · última rede válida primeiro"]
    PROFILES --> WIFI{"Wi-Fi disponível?"}
    WIFI -->|Sim| LAN["HTTPS LAN, mDNS e malha UDP"]
    WIFI -->|Não| AP["SoftAP e portal de provisionamento"]
    AP --> SETUP{"Primeiro acesso com senha inicial?"}
    SETUP -->|Sim| USB["Serial gera código de autorização"]
    USB --> PASSWORD["Portal exige nova senha do ponto de acesso"]
    PASSWORD --> FORM["Formulário de configuração"]
    SETUP -->|Não| FORM
    FORM --> TRIAL["Testa a conexão antes de gravar o perfil"]
    TRIAL -->|Conectou| CFG["Perfis e configuração na NVS"]
    TRIAL -->|Falhou| PROFILES
    CFG --> PROFILES
    LOOP --> BLE["BLE · brilho, volume, mudo e chirps"]
    BLE --> CFG
    LOOP --> SERIAL["Serial · comandos, configuração e telemetria"]
    LOOP --> LOCAL["Touch, botão BOOT, energia e personalidade"]
    LOOP --> AGENDA["Timer, alarmes, Pomodoro e relógio"]
    LAN --> CHAT["Fila de IA para chat e comandos textuais"]
    LAN --> RESULT["Consultas por ID · IA, malha unicast e PC"]
    CHAT --> RESULT
    SERIAL --> CHAT
    CHAT --> REST["Gemini REST ou comandos locais"]
    REST --> TOOLS["Ferramentas do robô"]
    VOZ --> LIVE["Gemini Live · áudio e chamadas de ferramentas"]
    LIVE --> TOOLS
    TOOLS --> AGENDA
    TOOLS --> MEM["Tarefas, memória e preferências"]
    TOOLS --> CAM["Câmeras · snapshots, ronda e eventos"]
    TOOLS --> MESH["Malha · pares, recados e sincronização"]
    TOOLS --> META["Hora, clima HTTPS, status e ações no PC"]
    MESH --> RESULT
    META --> RESULT
    LAN --> CAM
    LAN --> MESH
    LOCAL --> ANIM
    AGENDA --> ANIM
    CAM --> ANIM
    MESH --> ANIM
    VOZ --> ANIM
    ANIM --> OUT["TFT · rosto, boca, cards e relógio · LED RGB"]
    AGENDA --> SFX["Fila de efeitos e avisos"]
    LOCAL --> SFX
    MESH --> SFX
    SFX --> AMP["I2S TX e amplificador"]
    VOZ --> AMP
```

## Funcionalidades por subsistema

| Área | Funcionamento |
|---|---|
| Boot e serviços | `setup()` carrega a configuração, inicializa periféricos e módulos e sobe a rede. `loop()` despacha entradas, agenda, sensores, reconexão, HTTP e BLE. As tarefas de FreeRTOS executam captura, reprodução, efeitos, animação, IA, snapshots e diálogos de malha. |
| Entradas físicas | O microfone INMP441 usa I2S RX a 16 kHz. O touch responde a carinho e ações prioritárias, como silenciar alarmes ou dispensar visualizações. O botão BOOT participa dos controles locais e do provisionamento. |
| Voz e áudio | O modelo Edge Impulse detecta “Ciborgue” localmente. O firmware mantém pré-roll, usa RMS/VAD para atividade e transmite PCM ao Gemini Live após o wake. A saída usa I2S, com ganho, mudo, efeitos locais e movimento da boca a partir do áudio. Avisos e testes de fala usam texto como entrada e deixam o microfone fora da sessão. |
| Chat e ferramentas | Serial e HTTP encaminham texto à fila de IA. Comandos conhecidos podem seguir o caminho local, e o Gemini REST trata as demais solicitações conforme a configuração. Gemini Live e REST usam ferramentas do firmware para agir sobre agenda, memória, câmera, energia, LED e outras funções. O caminho offline de texto não fornece reconhecimento de fala offline. |
| Tela e LED | A animação atualiza emoções, transições do rosto, piscadas, boca, acessórios, cards e relógio. O TFT tem controles de brilho, rotação e inversão. O LED RGB segue o estado do robô ou um ajuste manual. |
| Agenda e tempo | Timer regressivo e Pomodoro rodam em memória. O Pomodoro alterna foco e pausa e pode ser cancelado. O gerenciador de alarmes mantém alarmes únicos ou recorrentes em NVS. Hora e calendário usam sincronização NTP, e os avisos podem atualizar tela, LED e áudio. |
| Tarefas e memória | O firmware mantém lista de tarefas, preferências e fatos persistentes. As ferramentas permitem criar, listar, concluir ou remover tarefas e propor, confirmar ou cancelar memórias. O briefing reúne hora, clima e tarefas. |
| Personalidade e energia | Interações alimentam humor, afeto e energia. O gerenciador de energia ajusta brilho, LED e comportamento conforme o modo. O sono conectado é um estado do firmware que pode manter voz e Wi-Fi disponíveis. |
| Wi-Fi e provisionamento | O firmware tenta conexão STA e aplica reconexão. O formulário HTTP de provisionamento é restrito ao SoftAP. Na rede LAN, a API de controle e telemetria usa HTTPS na porta 443, com certificado próprio do robô e autenticação por bearer. |
| Serial, BLE e clientes | A Serial opera a 115.200 baud e recebe comandos como `GET:STATUS`, `CFG:*`, `MIC:`, `CMD:*` e `EMOTION:`. Publica eventos `EVT:*`. O BLE GATT sincroniza brilho, volume, mudo e chirps com um cliente pareado. |
| Malha local | mDNS e UDP oferecem descoberta na LAN. A malha entre Ciborgues troca presença, recados, emoções, alertas, sincronização de agenda, coreografias e diálogos entre pares. |
| Câmeras | O firmware mantém perfis de câmeras, busca snapshots JPEG diretamente ou por bridge e mostra cards no TFT. Também oferece seleção de câmera, ronda, parada da visualização e tratamento de eventos de sentinela. |
| Serviços e diagnóstico | Ferramentas consultam clima, hora, temperatura do chip, RSSI, heap, PSRAM e uptime. A Serial publica telemetria, estado e eventos de integração. Ações destinadas ao PC são encaminhadas ao aplicativo que acompanha os eventos Serial. |

Alarmes podem tocar enquanto uma tarefa, um card ou o relógio permanece visível. A tela exibe o indicador **ALARME** nesse caso e usa o card de despertar quando o robô está ocioso. O LED sinaliza o alarme sem apagar a preferência de cor. O Gemini recebe fatos confirmados por pertinência à consulta. O firmware mantém as propostas de memória separadas dos fatos recuperáveis.

## Provisionamento e resultados da API

- O ESP32 mantém até cinco perfis de Wi-Fi. A configuração anterior é carregada como primeiro perfil quando ainda não existe uma lista. Uma rede candidata passa por um teste de conexão antes da gravação. Quando a lista está cheia, o portal pede que o usuário escolha um perfil para substituir. Pela API, os campos são `wifi_ssid`, `wifi_password` e, quando aplicável, `wifi_replace`.
- Na instalação nova, a senha inicial do ponto de acesso é `12345678`. Abra o portal, envie `CMD:AUTHORIZE_AP_SETUP` pela Serial e informe o código e a nova senha no formulário. O código vale por dois minutos e deixa de valer após a troca. Uma senha já gravada é preservada.
- O status HTTPS informa `lan_https_ready`, `wifi_profiles`, `wifi_config_status` e `ap_password_change_required`. A lista contém somente os nomes das redes. A consulta HTTPS e os eventos da Serial publicam o resultado do teste de conexão.
- A malha usa o envelope autenticado v2 e permite até três envios com o mesmo ID para operações direcionadas. A consulta `GET /api/mesh/result?id=...` informa se o destino confirmou a recepção. A consulta `GET /api/pc/result?id=...` registra resultado desconhecido quando o PC não confirma a execução.
- A consulta ao Open-Meteo valida o certificado e os campos da resposta. Quando ela falha, o firmware informa o horário e a última leitura válida para a mesma cidade, se ainda estiver em memória.

## Fluxo de voz atual

O Gemini sinaliza o fim da fala. O detector local admite novas falas durante a continuidade e acompanha a inatividade. O loop Live verifica três prazos independentes: 30 segundos de processamento por turno, 8 segundos de continuidade após a resposta e 5 minutos de sessão após conectar.

Em repouso, chamar “Ciborgue” é a única forma de iniciar escuta pelo microfone. Durante a resposta e a guarda de eco, o detector fica suspenso. Se o detector não estiver disponível, o firmware publica `wake_ready: false` na telemetria. O toque no BOOT não inicia escuta, `CMD:LISTEN` retorna `ERR:MANUAL_LISTEN_DISABLED` e `POST /api/listen` retorna `404`.

```mermaid
stateDiagram-v2
    [*] --> Repouso
    Repouso --> Ativacao: Edge Impulse detecta Ciborgue
    Ativacao --> EscutaAtiva: expressão curiosa e captura com pré-roll
    EscutaAtiva --> EscutaAtiva: handshake pendente aos 2 s / chirp
    EscutaAtiva --> Processamento: fala capturada e silêncio detectado
    Processamento --> Resposta: Gemini envia áudio
    Processamento --> Continuidade: turno concluído sem PCM audível
    Resposta --> Continuidade: turno concluído e saída I2S drenada
    Continuidade --> EscutaAtiva: nova fala iniciada antes de 8 s
    Continuidade --> Repouso: janela expira sem início válido
    Ativacao --> Repouso: Wi-Fi ou chave indisponível
    EscutaAtiva --> Repouso: falha, timeout de conexão ou cancelamento
    Processamento --> Repouso: falha ou cancelamento
    Resposta --> Repouso: falha de áudio ou sessão de aviso concluída
```

### O que mudou nesta rodada

- **Controle da sessão.** A tarefa de voz passou a controlar seis fases explícitas. A captura e a reprodução publicam sinais entre tarefas, e a geração de reprodução invalida notificações de sessões ou reproduções canceladas. O encerramento centraliza a limpeza e rearma o wake local após uma falha.
- **Continuidade.** Cada resposta concluída abre uma janela própria. O player confirma a drenagem do I2S antes de liberar a continuação e usa o término do turno para respostas sem PCM audível. O firmware verifica o horário estimado de início da fala e permite que a frase termine depois do prazo. A guarda de eco não estende a janela.
- **Rede e feedback.** O handshake Gemini roda em uma tarefa separada. Com Wi-Fi conectado, a tentativa pendente aos 2 segundos emite um chirp sem trocar a face. Aos 8 segundos, a sessão mostra falha e termina. Wi-Fi indisponível e chave ausente ou recusada geram reação de falha e chirp quando o som está habilitado. Em repouso, o monitor não faz consultas periódicas à internet.
- **Buffers e diagnóstico.** A captura comporta 700 ms de pré-roll e até 8 segundos de PCM a 16 kHz. O firmware detecta perdas do buffer de captura e escritas incompletas no I2S. Os novos eventos de diagnóstico informam a fase, a duração da conexão, o marcador de drenagem e a causa de falha.

### Arquivos alterados

| Arquivo | Alteração |
|---|---|
| [voice_manager.h](../include/voice_manager.h) | Fases da sessão, monitor de conexão, captura, reprodução e recuperação. |
| [voice_turn.h](../include/voice_turn.h) | Lógica de prazos da conexão e da continuidade, incluindo rollover. |
| [audio_hal.h](../include/audio_hal.h) | Verificação das escritas PCM e drenagem da fila DMA do I2S. |
| [gemini_live_client.h](../include/gemini_live_client.h) | Cancelamento do handshake, limites de conexão e identificação de rejeição HTTP da chave. |
| [test_voice_turn.py](../tests/test_voice_turn.py) | Verificações de integração no código e testes C++ de prazo, borda e rollover em host. |

## Validação e limites

### Agenda no firmware

Os oito timers regressivos ficam em RAM. `GET /api/timers` lista os timers, e `POST /api/timer` devolve o ID ao iniciar ou aceita um ID no cancelamento. A telemetria legada continua publicando o próximo timer.

Os 16 lembretes datados ficam em NVS. `POST /api/reminders` aceita `action: add`, `due_utc` em segundos Unix e `label`. Para cancelar, aceita `action: cancel` e `id`. `GET /api/reminders` retorna os pendentes e a hora de exibição local. Quando o relógio volta, as ocorrências vencidas são agrupadas em um alerta e no evento Serial `EVT:REMINDERS_DUE`. Alarmes recorrentes continuam no gerenciador existente, que inclui cada ocorrência do minuto no alerta consolidado.

### Fila de IA e modo seguro

A fila de IA tem quatro vagas. Pedidos pendentes conservam a vaga e resultados ficam disponíveis por 30 segundos após a conclusão. Se todas as vagas estiverem ocupadas, a API recusa o novo pedido.

Após dois resets anormais consecutivos, o modo seguro fica gravado. O robô inicia Serial, tela, configuração e rede de diagnóstico. A API LAN autenticada oferece consulta de status. Use `CMD:SAFE_EXIT` na Serial física para gravar a liberação e reiniciar em modo normal.

A Bancada obtém a impressão digital SHA-256 e a credencial pelo USB Serial. Antes de enviar o bearer na LAN, confirma a impressão digital no handshake HTTPS. O Gemini Live, o Gemini REST e o TTS usam o pacote de autoridades certificadoras do SDK e aguardam o relógio do firmware. Se precisar da senha do SoftAP, a porta Serial física oferece o comando `CMD:GET_AP_PASS`.

- **Host.** A suíte passou com 45 testes. A cobertura inclui limites de voz, virada do contador, seleção do robô autenticado e um servidor TLS local que confirma que o bearer só é recebido após validar a impressão digital.
- **Build.** `pio run -e esp32-s3-devkitc-1` gerou `firmware.bin`. O build reportou 89.384 bytes de RAM estática (27,3%) e 2.289.909 bytes da partição de programa (68,5%).
- **Bancada pendente.** A última inspeção detectou somente COM1. Ainda falta verificar o pareamento USB do ESP32-S3, a persistência do certificado após reiniciar, o acesso por HTTPS, o portal no SoftAP e a conexão do Gemini após sincronizar o relógio. A bancada também precisa medir o marcador de fim de áudio, testar fala na borda de 8 segundos e verificar a guarda de eco.

O mapa foi conferido com [o ponto de entrada do firmware](../src/main.cpp), [o README](../README.md) e os módulos em `include/`. As auditorias anteriores registram achados e trabalho de manutenção além do escopo desta alteração.
