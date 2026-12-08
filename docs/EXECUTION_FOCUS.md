# Onix360 — plano de execução integrado

Este documento define a ordem de trabalho para aproximar o Onix360 da execução comprovada de jogos comerciais. É um plano técnico de implementação; itens listados como prioridade não devem ser tratados como já implementados.

## Prioridade máxima: caminho completo até a primeira imagem

1. **Mídia e executáveis**
   - XEX solto: validar cabeçalho, segurança/criptografia, transformações LZX, hashes de páginas, mapeamento PE, relocations e imports.
   - ISO Xbox 360: identificar a mídia, ler XDVDFS/XGD conforme aplicável, localizar o executável e transmitir os dados sem carregar a imagem inteira na RAM.
   - GOD/SVOD: validar cabeçalho e fragmentos, reconstruir o fluxo de dados com limites, localizar `default.xex` e evitar extração integral desnecessária.
   - XBLA/STFS: validar pacote, árvore de diretórios, metadados e extração/streaming seguro do executável e conteúdo necessário.
   - XBE: manter como formato separado do Xbox original. Primeiro implementar identificação e inspeção segura; execução exige CPU x86 do Xbox, NV2A, MCPX, kernel e APIs próprios. Não encaminhar XBE ao loader XEX.
   - Outros formatos: detectar por conteúdo/assinatura e metadados, não confiar somente na extensão. Rejeitar formatos desconhecidos com diagnóstico claro.

2. **Kernel Xbox 360 / XAM**
   - Conferir ordinais, assinaturas, convenções de chamada e estruturas big-endian com referências confiáveis.
   - Completar imports essenciais para inicialização, memória virtual, threads, sincronização, TLS, arquivos, temporizadores e serviços XAM.
   - Implementar espera/bloqueio entre threads com scheduler e filas reais; não simular sincronização concorrente.
   - Preservar isolamento e rollback de sessão ao falhar ou trocar de título.

3. **CPU Xenon**
   - Expandir PowerPC de 64 bits, exceções/interrupções, branches, loads/stores, FPU/FPSCR e VMX/VMX128.
   - Criar testes de instruções com vetores independentes e testes de integração com código guest.
   - Fechar cobertura PowerPC/Xenon por grupos de instruções, validar semântica de FPU/FPSCR e VMX/VMX128, exceções, interrupções, timebase/DEC e comportamento multicore; a presença do interpretador não significa ISA completa.
   - Medir ciclos guest por instrução/bloco e preservar sincronização com temporizadores e scheduler ao aplicar ajustes de clock.
   - Não confundir cobertura de instruções isoladas com execução de um jogo.

4. **GPU Xenos — prioridade gráfica principal**
   - Manter backends host Vulkan 1.2, OpenGL 4.6 Core e Direct3D 11; requisitos, seleção, fallback e critérios de validação estão em `docs/GRAPHICS_BACKENDS.md`. Vulkan/OpenGL permanecem não implementados até haver código nativo, build e testes aprovados.
   - Substituir extensões gráficas internas de teste por decodificação documentada de pacotes PM4 e semântica real dos registros.
   - Avançar estado de GPU, render targets, formatos de superfície, tiling/swizzle, texturas, vertex fetch, primitivas e sincronização.
   - Implementar tradução de shaders Xenos para o backend host e validar pixels com testes de referência.
   - Integrar apresentação real na janela; uma textura off-screen ou framebuffer sintético não comprova renderização de jogo.
   - Concluir decodificação PM4 nativa, registros com side effects, draw/dispatch, vertex/index fetch, rasterização, depth/stencil/blend, formatos e tiling reais, cache e tradução de shaders; extensões de desenho internas não são comandos de jogo.

5. **Áudio e controles**
   - Áudio: caminho XMA, decodificação, mixagem, buffers limitados e sincronização com o relógio do jogo.
   - Controles: XInput, mapeamento configurável, gatilhos, sticks, deadzones e encaminhamento dos estados para APIs guest.
   - Testar latência, overflow, reconexão e sessões longas.

## Frentes permanentes

6. **Memória e estabilidade**
   - Medir memória residente/comprometida do processo e picos por subsistema.
   - Reduzir cópias e alocações temporárias no loader, mídia, RAM guest, GPU e áudio.
   - Usar leitura em blocos para ISO/GOD/STFS quando possível; impor limites e liberar buffers após cada estágio.
   - Tratar falhas de alocação com erro recuperável e rollback, sem deixar estado parcial.
   - Criar testes de stress, limites artificiais, carregamentos repetidos e sessões longas. A meta de 4 GB é uma meta de otimização, não garantia de que todo jogo caiba nessa RAM.

7. **Menus e configurações**
   - Conectar cada opção de menu ao subsistema real: renderer, escala, VSync, modo CPU, limite de memória/cache, áudio, controles e caminhos de biblioteca.
   - Persistir configurações e validar leitura/escrita, valores inválidos e restauração de padrões.
   - Exibir estado real do jogo, formato detectado, fase de carregamento e diagnóstico de erro.
   - Não apresentar controles decorativos como opções funcionais se ainda não alteram o backend.
   - Controles de desempenho: limite de FPS/sem limite, VSync, frame skip, ajuste de clock guest (underclock/normal/overclock) e perfil por jogo; distinguir pacing de apresentação de aumento real da velocidade de simulação.

## Estado confirmado — sincronização e scheduler (2026-12-04)

- A execução de CI `47456221926` concluiu com sucesso os jobs Linux e Windows; ambos passaram em configuração, build e testes. No Windows também passaram o diagnóstico de integração Xenon e o empacotamento ZIP portátil.
- As barreiras `ISYNC`, `SYNC`, `LWSYNC` e `EIEIO` têm implementação inicial e testes automatizados. A validação de CI não comprova, por si só, a execução simultânea dos três núcleos Xenon nem o modelo completo de coerência de memória guest.
- O scheduler atual é cooperativo, determinístico e executa trocas somente em pontos explícitos; ele não cria threads host nem implementa preempção Xbox. Eventos e semáforos possuem filas de espera e integração com bloqueio/liberação de threads guest.
- As seções críticas RTL (ordinais `0x0125`, `0x012E`, `0x012F`, `0x0130`) cobrem inicialização, aquisição sem contenção e recursividade. Aquisição concorrida ainda não bloqueia e enfileira a thread; o callback de serviço precisa ser integrado ao fluxo de troca de contexto antes de habilitar esse caso.
- Próximo marco de sincronização: desenhar e testar a transição atômica de syscall para thread bloqueada, fila FIFO por endereço da seção crítica, transferência de propriedade no unlock, cancelamento de waiter em término e restauração coerente de snapshots. Não declarar esse marco concluído até testes de dois ou mais threads guest demonstrarem ausência de deadlock, perda de wakeup e roubo de lock.

## Estado confirmado — CPU Xenon (2026-12-05)

- `MFSPR` reconhece o SPR 287 (PVR) com leitura privilegiada e valor-base de família Xenon `0x00710000`. A identificação ainda não é configurável por revisão/console; não tratar esse valor como identificação exata de cada unidade.
- O decodificador aceita `DCBST`, `DCBF`, `DCBTST`, `DCBT` e `ICBI` como hints sem efeito porque o modelo atual não mantém caches guest separados. `DCBI` exige supervisor.
- `DCBZ` mantém a operação de zerar o bloco alinhado de 32 bytes; não confundir os hints de cache com coerência ou invalidação de caches reais.
- Testes automatizados foram adicionados para PVR e operações de cache. A CI Linux/Windows desses commits ainda precisa concluir; até lá, build/testes permanecem pendentes.

## Critérios de validação

- **Código implementado:** alteração existe no repositório.
- **Build validada:** compilação concluída na CI para a plataforma indicada.
- **Testes validados:** testes automatizados concluídos, com totais e falhas registrados.
- **Boot de homebrew:** executável de teste real inicia e progride.
- **Jogo comercial:** título comercial inicia com evidência reproduzível; imagem, áudio, controles e estabilidade são avaliados separadamente.
- **Compatibilidade jogável:** só declarar quando houver sessão jogável observada, não apenas carregamento do arquivo.

## Ordem operacional das próximas entregas

1. Fechar a CI atual e corrigir regressões antes de empilhar mudanças.
2. Auditar o loader XEX e o fluxo de imports/kernel com foco no primeiro ponto de falha real.
3. Auditar o processador Xenos e separar claramente PM4 nativo suportado de comandos internos de teste.
4. Reduzir o pico de RAM no caminho de mídia e na criação da sessão guest.
5. Conectar áudio, controles e opções de menu ao ciclo real de execução.
6. Expandir a matriz de testes de XEX, ISO, GOD/SVOD e XBLA/STFS; manter XBE em trilha própria do Xbox original.

A versão e o percentual global só avançam após marcos técnicos implementados e validados. O controlador inicial de desempenho oferece escala do orçamento de instruções e pacing/frame skip, mas ainda não é um overclock físico do Xenon nem garante mais FPS; sua integração ao loop de apresentação e temporizadores guest requer validação. Nenhum item deste plano, isoladamente, comprova que um jogo comercial já funciona.
