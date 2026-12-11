# Acompanhamento da auditoria do firmware

O inventário usa a auditoria do ZIP de 10/12/2026. Cada item exige evidência da revisão local antes do encerramento.

| Achado | Prioridade | Título da auditoria | Situação |
|---|---|---|---|
| CIB-001 | P1 | O microfone perde a detecção local quando a ativação ocorre sem rede ou sem chave | Correção de voz implementada. Recuperação em placa pendente. |
| CIB-002 | P1 | A janela de 8 segundos pode expirar durante a nova fala ou enquanto o modelo prepara a resposta | Prazo revisto e testado em host. Ensaio da borda em placa pendente. |
| CIB-003 | P1 | Múltiplas tarefas sobrescrevem o estado global e a face | Controle do turno revisto. Propriedade dos demais estados em revisão. |
| CIB-004 | P1 | Fim da fila PCM é tratado como fim do áudio | Drenagem I2S implementada. Medição em placa pendente. |
| CIB-005 | P1 | Fallback por energia envia áudio ambiente antes de validar o nome | A captura da sessão exige wake local. Avisos e testes de fala usam entrada de texto, com o microfone fora da sessão. Teste em placa pendente. |
| CIB-006 | P2 | Nome configurável da rede não altera o nome de ativação | Revalidação individual pendente. |
| CIB-007 | P1 | Início da fala pode ser perdido entre wake, efeitos sonoros e handshake | Revalidação individual pendente. |
| CIB-008 | P1 | O turno Live mistura duas decisões de fim de fala e pode enviar áudio enquanto pensa | Gemini decide o fim de fala. O firmware reconhece `ACTIVITY_END` ou o início da resposta e deixa de enviar PCM durante processamento. Teste de sessão real pendente. |
| CIB-009 | P1 | Alocações obrigatórias e erros de criação de tarefas não são propagados | Voz e fila de IA verificam a prontidão antes de aceitar pedidos. A voz publica `voice_ready` e recusa escuta quando o I2S, os buffers ou as tarefas estão indisponíveis. Os demais módulos seguem em revisão. |
| CIB-010 | P2 | Eco é tratado por descarte temporal, sem cancelamento acústico | Revalidação individual pendente. |
| CIB-011 | P1 | Operações Live falham sem resultado para o solicitante e sessão fica sem prazo absoluto | Limite de cinco minutos após conectar e 30 segundos de processamento por turno, verificados no loop Live. Confirmação final por solicitação e teste em placa pendentes. |
| CIB-012 | P2 | A reprodução conta áudio recebido como áudio tocado e pode perder cauda ou trechos | Revalidação individual pendente. |
| CIB-013 | P2 | Expressão emocional da resposta Live é parcial e a face curiosa pode ser coberta | Revalidação individual pendente. |
| CIB-014 | P2 | Modo sono e escuta passiva têm semânticas conflitantes | Revalidação individual pendente. |
| CIB-015 | P3 | Duas rotas de voz antigas permanecem no código sem entrada ativa | Revalidação individual pendente. |
| CIB-016 | P2 | Anúncios são descartados se existe sessão Live, falta conexão ou a fila enche | Revalidação individual pendente. |
| CIB-017 | P0 | Rotas de provisionamento expõem configuração e segredos na interface HTTP compartilhada | Portal restrito ao SoftAP no código. Administração LAN usa a API autenticada em HTTPS. Teste em placa pendente. |
| CIB-018 | P0 | Cliente Gemini desativa validação de identidade TLS | Live, REST e TTS usam o pacote de CAs do SDK. Falta validar handshake, relógio e rejeição de certificado inválido em placa. |
| CIB-019 | P1 | API LAN em HTTP expõe o bearer em trânsito e a Serial imprime segredos | API LAN migrada para HTTPS no firmware novo. Pareamento pela Serial física publica a impressão digital e a credencial mediante comando. Teste de host confirmou a verificação do certificado antes de enviar o bearer. Teste em placa pendente. |
| CIB-020 | P1 | Autenticação da malha é opcional e não cobre toda a mensagem | Envelope v2 com HMAC-SHA256 sobre o payload integral. HELLO legado restrito a presença. Falta ensaio entre dispositivos e revisão de concorrência. |
| CIB-021 | P1 | API HTTP aplica limites tarde e aceita ações com JSON inválido ou defaults perigosos | Limite antes da leitura HTTPS, rejeição de JSON malformado e campos obrigatórios em timer, Pomodoro e alarmes. Revisão dos campos das demais rotas pendente. |
| CIB-022 | P1 | Tarefa de IA sobrescreve resultado em andamento antes de admitir novo pedido | A fila recusa novos pedidos quando as quatro vagas estão reservadas. Resultados permanecem disponíveis por 30 segundos após concluir. |
| CIB-023 | P1 | Estruturas persistentes e temporizadores têm acesso concorrente sem proprietário | Alarmes, tarefas, memórias e timers recebem proteção por mutex ou execução no loop. Concorrência entre os demais módulos segue em revisão. |
| CIB-024 | P1 | To-do pode crescer além de 20 e confirmar gravação que falhou | Novas tarefas respeitam o limite de 20 e só são publicadas após gravação bem-sucedida. Listas legadas acima do limite continuam visíveis para limpeza. |
| CIB-025 | P2 | Confirmação e correção de memória têm semânticas diferentes por canal | Revalidação individual pendente. |
| CIB-026 | P1 | Persistência sinaliza sucesso mesmo com falha e regenera IDs em leituras | Tarefas, alarmes e memórias preservam o estado quando a gravação falha. Tarefas e alarmes persistem contador e registros no mesmo valor NVS. Configuração Wi-Fi e outros módulos ainda em revisão. |
| CIB-027 | P2 | Contexto usa todos os fatos, sem busca de relevância e sem memória episódica Live | Revalidação individual pendente. |
| CIB-028 | P2 | Estatísticas de interação influenciam ganho, mas não escolhem estratégia de chirps | Revalidação individual pendente. |
| CIB-029 | P1 | Malha UDP compartilha socket e tabela de peers com tarefas de diálogo e IA | O loop Arduino é dono do socket e da tabela. Diálogo e IA enviam pedidos por fila, e os leitores usam um snapshot protegido. Teste entre robôs pendente. |
| CIB-030 | P2 | Diálogo mesh não correlaciona uma conversa nem confirma destino ou entrega | Revalidação individual pendente. |
| CIB-031 | P2 | Comandos externos retornam aceitação sem refletir execução e alguns bloqueiam loop | Revalidação individual pendente. |
| CIB-032 | P1 | Timer único substitui o anterior e o término falha ao cruzar rollover | Oito timers em RAM, lista e cancelamento por ID. Status legado aponta para o próximo timer. Rollover verificado na compilação e teste em placa pendente. |
| CIB-033 | P1 | Dois alarmes no mesmo minuto ou durante toque podem resultar em ocorrência perdida | O alerta agrega as ocorrências do minuto e publica seus IDs, inclusive durante toque ativo. Teste em placa pendente. |
| CIB-034 | P2 | Lista de tarefas, despertador e timer não formam um agendador de lembretes com data | Dezesseis lembretes em NVS, prazos em UTC e alerta consolidado após sincronizar o relógio. Teste de persistência e disparo em placa pendente. |
| CIB-035 | P2 | O parser textual offline pode executar a ação contrária à intenção | Revalidação individual pendente. |
| CIB-036 | P2 | Serviço LAN pode anunciar prontidão após falha e mDNS é igual para todos | Revalidação individual pendente. |
| CIB-037 | P2 | Preferência de sentinela não protege a atuação do evento de câmera | Eventos exigem sentinela ativa e perfil cadastrado e habilitado. Teste em placa pendente. |
| CIB-038 | P1 | Busca de snapshots aceita destino amplo e redirects sem política de origem | Snapshots restritos a IPv4 privado e sem redirects. Eventos usam a origem do perfil salvo. Teste com câmeras e bridge pendente. |
| CIB-039 | P2 | Snapshot atrasado pode reabrir ou sobrepor o visor da câmera | Revalidação individual pendente. |
| CIB-040 | P2 | Render copia listas e várias Strings a cada frame e compartilha retenção de locks | Revalidação individual pendente. |
| CIB-041 | P2 | Framing Serial e telemetria são inconsistentes | Revalidação individual pendente. |
| CIB-042 | P2 | Ajustes BLE podem ficar salvos sem serviço ativo e escrevem em flash a cada ajuste | Revalidação individual pendente. |
| CIB-043 | P2 | Calibração de touch usa base fixa quando todas as amostras são rejeitadas | Revalidação individual pendente. |
| CIB-044 | P2 | Deadline de IA é compartilhado e a contenção TLS não inclui Live | Revalidação individual pendente. |
| CIB-045 | P1 | Parser WebSocket trata comprimento remoto antes de validar faixa e protocolo | Recepção valida opcode, máscara, fragmentação e comprimento antes da conversão e alocação. Falta teste em sessão real. |
| CIB-046 | P2 | Sessões de anúncio continuam expondo ferramentas ao modelo | Anúncios e testes de fala abrem sessão sem esquema de ferramentas e ignoram chamadas de ferramentas. Teste em sessão real pendente. |
| CIB-047 | P3 | Funções de UI e flags têm contratos de operação incompletos | Revalidação individual pendente. |
| CIB-048 | P3 | Firmware depende de versões flutuantes e não tem suíte própria no ZIP | Revalidação individual pendente. |
| CIB-049 | P2 | Formulário pode substituir a senha Wi-Fi mesmo quando usuário só altera preferências | Revalidação individual pendente. |
| CIB-050 | P2 | Ações do PC são declaradas executadas sem retorno de execução | Revalidação individual pendente. |
| CIB-051 | P2 | Modo seguro mantém módulos que podem ter causado reset | Boot de diagnóstico separado e persistente. `CMD:SAFE_EXIT` pela Serial física libera o boot normal. Teste de reset e persistência em placa pendente. |
| CIB-052 | P2 | Clima envia localização em HTTP e aceita resposta incompleta como medição | Revalidação individual pendente. |
| CIB-053 | P2 | Estado visual e saúde do áudio podem ser falsos em diagnósticos | Revalidação individual pendente. |
| CIB-054 | P3 | Cancelamento de alarme e tarefas mistura ID com posição | Comandos com ID inválido retornam erro sem usar a posição da lista. Testes de NVS e integração em placa pendentes. |
| CIB-055 | P3 | Gesto de rede não sincroniza atraso anunciado e jogo não fecha a rodada nos dois lados | Revalidação individual pendente. |
| CIB-056 | P2 | Estado ativo do portal pode ser publicado mesmo após falha ao subir AP/DNS | Ativação só é publicada após SoftAP, endereço e DNS iniciarem. Falha devolve erro e desfaz a tentativa. Teste em placa pendente. |
| CIB-057 | P2 | Prontidão de escuta manual e cancelamento não têm identificação nem timeout de aceite | Escuta manual e interrupção manual removidas. A telemetria publica `wake_ready`. Wake em repouso, continuidade e guarda de eco ainda exigem ensaio em placa. |
| CIB-058 | P2 | Fallback guarda áudio remoto antes de confirmar wake e pausa entrada pelo buffer | Revalidação individual pendente. |
| CIB-059 | P3 | Feedback de LED mascara entrada desconhecida e disputa modos temporários | Revalidação individual pendente. |
| CIB-060 | P4 | Métricas atuais não sustentam diagnóstico de funcionamento prolongado | Revalidação individual pendente. |
| CIB-061 | P2 | Tempo e autenticação do cliente HTTP são aplicados em pontos distintos do fluxo | Revalidação individual pendente. |
| CIB-062 | P1 | Perfil sem tela física não compila | Estado do display disponível na variante virtual, que compilou após a correção. Build da revisão atual em verificação. |
| CIB-063 | P3 | Port do wake tem seleção duplicada e framework emite warning de UART | Revalidação individual pendente. |
