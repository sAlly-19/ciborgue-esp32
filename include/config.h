#ifndef CIBORGUE_CONFIG_H
#define CIBORGUE_CONFIG_H

#include <Arduino.h>

// ============================================================================
// 1. FLAGS DE HARDWARE (Mude para 1 assim que as peças chegarem do AliExpress)
// ============================================================================
#ifndef ENABLE_PHYSICAL_DISPLAY
#define ENABLE_PHYSICAL_DISPLAY 1   // 1 = Ativa Tela Estardyn 2.01" TFT 240x296 (JD9853 SPI)
#endif
#ifndef ENABLE_PHYSICAL_AUDIO
#define ENABLE_PHYSICAL_AUDIO   1   // 1 = Ativa Microfone INMP441 + Amplificador MAX98357A (I2S)
#endif
#ifndef ENABLE_TOUCH_SENSOR
#define ENABLE_TOUCH_SENSOR     1   // 1 = Ativa Sensor Touch Capacitivo Nativo no GPIO 1 (Carinho na Cabeça)
#endif

// ============================================================================
// 2. PINOUT SEGURO PARA ESP32-S3-WROOM-1 (N16R8 - Evita GPIOs 26-37 da PSRAM/Flash)
// ============================================================================

// LED RGB Onboard (WS2812 Endereçável)
#define PIN_RGB_LED         48

// Botão Físico BOOT na placa (GPIO 0, pull-up interno para GND)
#define PIN_BOOT_BUTTON      0
#define BOOT_PORTAL_HOLD_MS 3000UL

// Sensor de Carinho na Cabeça (Touch Capacitivo Nativo Touch1 do ESP32-S3)
#define PIN_TOUCH_HEAD       1      // GPIO 1 (Basta ligar a um pad/fita metálica no topo da cabeça)
#define TOUCH_SLEEP_WAKE_DELTA 9000

// Tela Estardyn 2.01" TFT LCD 240x296 (Controlador JD9853 - SPI 8 Pinos)
// Serigrafia dos 8 pinos: GND | VCC (3.3V) | SCL | SDA | RES | DC | CS | BLK
#define PIN_TFT_SCK         12      // Pino SCL da tela
#define PIN_TFT_MOSI        11      // Pino SDA da tela
#define PIN_TFT_RES         10      // Pino RES (Reset) da tela
#define PIN_TFT_DC           9      // Pino DC (Data/Command) da tela
#define PIN_TFT_CS          13      // Pino CS (Chip Select) da tela
#define PIN_TFT_BLK         14      // Pino BLK (Backlight) da tela

// Dimensões da Tela (Modo Paisagem Horizontal: 296x240)
#define TFT_AWAKE_BRIGHTNESS 255
#define TFT_NATIVE_WIDTH   240
#define TFT_NATIVE_HEIGHT  296
#define FACE_SCREEN_W      296
#define FACE_SCREEN_H      240

// Microfone Digital I2S (INMP441) - Porta I2S_NUM_0
#define PIN_I2S_MIC_SCK      4      // SCK / BCLK
#define PIN_I2S_MIC_WS       5      // WS / LRCK
#define PIN_I2S_MIC_SD       6      // SD / DOUT (L/R no GND = Canal Esquerdo)

// Amplificador de Áudio I2S (MAX98357A) - Porta I2S_NUM_1
#define PIN_I2S_AMP_BCLK    15      // BCLK
#define PIN_I2S_AMP_LRC     16      // LRC / WS
#define PIN_I2S_AMP_DIN      7      // DIN

// ============================================================================
// 3. PARÂMETROS DE REDE, NTP E IA GEMINI
// ============================================================================
#define SERIAL_BAUD_RATE    115200
#define SERIAL_RX_BUF_SIZE  4096
#define SERIAL_MAX_CMD_LEN  2048
#define CMD_SAY_MAX_LEN     320
#define HTTP_MAX_BODY_BYTES 8192
#define HTTP_RATE_LIMIT_RPS 10
#define PORTAL_AUTO_CLOSE_MS (10UL * 60UL * 1000UL)
#define AI_JOB_DEADLINE_MS  12000UL
#define NTP_SERVER_1        "pool.ntp.org"
#define NTP_SERVER_2        "time.nist.gov"
#define GMT_OFFSET_SEC      (-3 * 3600) // Horário de Brasília (UTC-3)
#define DAYLIGHT_OFFSET_SEC 0

#define GEMINI_MODEL_NAME   "gemini-3.1-flash-lite"
#define MAX_CHAT_HISTORY    8           // Últimas 8 mensagens no contexto

// ============================================================================
// 4. PORTAL CATIVO, SONO INTELIGENTE, SFX NATIVO E CIRCUIT BREAKER OFFLINE
// ============================================================================
#define CAPTIVE_AP_SSID              "Ciborgue-Setup"
#define WIFI_BOOT_CONNECT_TIMEOUT_MS 10000UL

#define SLEEP_ECO_TIMEOUT_MS         (5UL * 60UL * 1000UL)   // 5 min -> Estágio 1 Eco/Sonolento
#define SLEEP_LIGHT_TIMEOUT_MS       (15UL * 60UL * 1000UL)  // 15 min -> Estágio 2 Light Sleep

#define SFX_SAMPLE_RATE              16000
#define SFX_IDLE_MIN_MS              120000UL                // 2 min mínimo entre chirps ociosos
#define SFX_IDLE_MAX_MS              240000UL                // 4 min máximo entre chirps ociosos

#define VOICE_SAMPLE_RATE            16000
#define VOICE_MAX_RECORD_SEC         4
#define VOICE_PREROLL_MS             700
#define VOICE_SILENCE_STOP_MS        650
#define VOICE_ECHO_GUARD_MS          350
#define VOICE_VAD_DEFAULT_THRESH     480
#define VOICE_WAKE_DEFAULT_THRESH_PCT 75
#define GEMINI_LIVE_MODEL            "gemini-3.8-live"
#define LIVE_SESSION_IDLE_MS         8000UL
#define LIVE_SESSION_MAX_MS          300000UL
#define LIVE_PROCESSING_MAX_MS       30000UL
#define LIVE_CHUNK_SAMPLES           640
#define GEMINI_TTS_MODEL             "gemini-3.8-flash-lite-tts"
#define GEMINI_TTS_DEFAULT_VOICE     "Puck"

#define GEMINI_CONNECT_TIMEOUT_MS    5500
#define GEMINI_CIRCUIT_OPEN_MS       60000UL
#define GEMINI_CIRCUIT_FAIL_THRESHOLD 2

// ============================================================================
// 5. WIDGETS FULL-SCREEN, DESPERTADORES RECORRENTES E PERSONALIDADE NVS
// ============================================================================
#define ALARM_MAX_SLOTS              6
#define ALARM_AUTO_STOP_MS           60000UL                 // Para alarme automaticamente em 60s
#define ALARM_RING_REPEAT_MS         2600UL                  // Repete SFX enquanto toca
#define WIDGET_DEFAULT_DURATION_MS   8000UL                  // Duração dos cards temporários (8s)

#define PET_DECAY_INTERVAL_MS        (20UL * 60UL * 1000UL)  // Decaimento suave a cada 20 min ocioso
#ifndef PET_REACTION_HOLD_MS
#define PET_REACTION_HOLD_MS         5000UL  // Tempo da expressao apos a interacao, em ms.
#endif
#define PET_NVS_MIN_SAVE_MS          (5UL * 60UL * 1000UL)   // Intervalo mínimo de escrita na Flash NVS
#define PET_AUTONOMOUS_MIN_MS        180000UL                // 3 min entre micro-reações autônomas
#define PET_AUTONOMOUS_MAX_MS        360000UL                // 6 min máximo

// ============================================================================
// 6. REDE MULTI-CIBORGUE LAN (UDP 4211 + HMAC) E CAMERAS WI-FI (OLHO MAGICO)
// ============================================================================
#define MESH_UDP_PORT                4211
#define MESH_PEER_TTL_MS             35000UL
#define MESH_HELLO_INTERVAL_MS       15000UL
#define MESH_MAX_PEERS               8
#define MESH_MAX_DIALOG_TURNS        4
#define MESH_DIALOG_COOLDOWN_MS      60000UL

#define CAM_MAX_PROFILES             4
#define CAM_VIEW_DEFAULT_TIMEOUT_MS  30000UL
#define CAM_ALERT_TIMEOUT_MS         15000UL
#define CAM_FRAME_INTERVAL_MS        1000UL
#define CAM_MAX_JPEG_BYTES           (64U * 1024U)
#define CAM_HTTP_CONNECT_TIMEOUT_MS  3000
#define CAM_HTTP_READ_TIMEOUT_MS     6000
#define CAM_ERROR_BACKOFF_MS         2500UL

#endif // CIBORGUE_CONFIG_H
