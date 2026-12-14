# Áudio e entrada — estado de integração

## Entrada de teclado e mouse

- O adaptador Win32 KeyboardMouseBackend lê somente quando a janela do Onix360 está em primeiro plano; perde o foco e zera o estado para evitar teclas presas.
- Mapeamento inicial: WASD para stick esquerdo, setas para D-pad, Enter para Start, Esc para Back, Espaço/E/Q/R para A/B/X/Y, botões esquerdo/direito do mouse para ombros/gatilhos e movimento relativo do mouse para stick direito.
- A entrada passa pela mesma ControllerMapping configurável e chega ao XenonCore como estado de controle, que é serializado no serviço XAM XamInputGetState.
- Quando há XInput físico conectado, ele tem prioridade; teclado/mouse é fallback para o primeiro jogador. Não há fusão simultânea das duas fontes neste estágio.
- O frontend atualiza o HWND e o mapping configurado antes de cada lote de execução. O adaptador não intercepta entrada quando outra aplicação está ativa.

## Áudio

- AudioEngine mantém uma fila limitada de PCM16 estéreo e possui saída host WinMM waveOut no Windows.
- Pcm16Mixer soma fontes PCM estéreo de mesmo tamanho com saturação PCM16, rejeitando entradas incompatíveis sem alterar o buffer de saída.
- Isso é infraestrutura de mixagem PCM host, não um decodificador XMA. O fluxo de áudio dos jogos ainda requer parser de comandos/voice state XMA, decodificação por blocos, resampling, mixagem sincronizada ao relógio guest e envio contínuo à saída.
- A saída atual waveOut reproduz blocos de forma síncrona; latência baixa e reprodução contínua ainda não estão validadas.

## Validação e limites

- Testes de unidade cobrem a tradução de teclas/mouse para o estado de gamepad e soma/saturação de PCM.
- Esses testes não comprovam XAM de um título comercial, decodificação XMA, sincronização audiovisual nem áudio de jogo.
