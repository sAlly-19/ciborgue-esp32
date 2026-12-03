# Changelog — App de Bancada (Ciborgue)

Assinatura: Café - Sistemas & Softwares

## [bancada-v1.0.0] - 2026-12-03

### Interface e Estúdio de Bancada (PySide6)
- Redesign em 3 zonas com palco fixo `296x240`, barra lateral de navegação, barra superior unificada e temas **Dark** e **Light**.
- Ícones vetoriais desenhados em código (`QPainter`), política estrita de **zero emojis** e diálogos customizados (`ToastBanner` e `ConfirmDialog`).
- Assinatura discreta **Café - Sistemas & Softwares** na barra lateral e nos relatórios de diagnóstico.

### Logging, Diagnóstico e Cofre Local
- Logging estruturado rotativo em JSONL (`logs/ciborgue_bancada.jsonl`) com `corr_id`, nível configurável (`INFO`/`DEBUG`) e sanitização automática de segredos e caminhos locais.
- Geração sob demanda de relatório de diagnóstico portável (`JSON` e `TXT`) em `diagnostics/`.
- Cofre local criptografado via Windows DPAPI (`ciborgue_cameras.local.json`) para senhas de câmeras e chave de grupo LAN.

### Painel Multi-Ciborgue LAN e Câmeras Wi-Fi
- Cliente e painel Multi-Ciborgue LAN (descoberta UDP `4211`, HMAC-SHA256, nó virtual de teste e 5 interações integradas).
- Painel e bridge HTTP de Câmeras Wi-Fi (descoberta ONVIF WS-Discovery, teste de protocolo HTTP JPEG/RTSP, ponte `ffmpeg`, Olho Mágico `296x240`, Gemini Vision, Sentinela e Ronda Automática).

### Auto Update Híbrido
- Verificação automática no startup (com toggle em `QSettings`) e manual em `NVS e Diagnóstico`, compatível com tags dedicadas (`bancada-vX.Y.Z`) e unificadas (`vX.Y.Z`).
- Download em staging com allowlist estrita HTTPS, validação de redirecionamentos, verificação **SHA-256 obrigatória** para pacotes oficiais, bloqueio anti-Zip-Slip e preservação garantida de `.env`, cofre DPAPI e logs locais.
