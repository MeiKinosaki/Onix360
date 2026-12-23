**API de RAM somente-leitura (21/12/2026):** removida a sobrecarga mutável de `PhysicalMemory::raw_bytes()`; a API agora só expõe `span<const uint8_t>`. Escritas devem passar por `write()` (acesso guest com permissões) ou `write_backing()` (operação privilegiada e rastreada). O contador `write_generation()` documenta agora ambas as APIs e restauração de snapshot, mas continua diagnóstico, não prova suficiente para cache até auditar todos os caminhos de mutação externos e de DMA. Os testes conhecidos que inspecionavam bytes foram adaptados para vista const. Ainda falta varredura completa de consumidores em todos os fontes, compilação e execução dos testes.

**Testes de memória sem mutação direta via span bruto (21/12/2026):** os testes de snapshot físico, restauração de snapshot do Xenon e alteração de PTE HTAB foram migrados de escrita por `raw_bytes()` para `PhysicalMemory::write_backing()`. O loader XEX agora também usa vistas const tanto para ler a imagem staged quanto para consultar o tamanho/limites da RAM de destino. Isso deixa os usos mutáveis identificados nessas áreas fora dos testes de memória/HTAB e do loader, mas a sobrecarga mutável pública de `raw_bytes()` permanece disponível e outros arquivos ainda precisam ser auditados antes de removê-la. A atualização de PTE de teste é explicitamente privilegiada e rastreada; não representa um novo caminho guest de software. Compilação e testes ainda não executados.

**Execução Xenon sem span mutável da RAM (21/12/2026):** o loop de execução agora chama `cpu::execute(..., {}, ..., &bus)`. O barramento fornece callbacks de leitura, escrita e fetch, todos usando `PhysicalMemory::read/write`; portanto, o span mutável bruto anterior era redundante no caminho real do Xenon e foi removido. A API de baixo nível do interpretador ainda conserva seu fallback de memória para testes/ferramentas que não forneçam barramento. O loader XEX também lê a imagem staged por uma vista const de `raw_bytes()`; a escrita final continua passando por `write_backing()`. Isso reduz duas exposições mutáveis de produção, mas não prova que todos os usos mutáveis em todo o repositório foram eliminados. Build e testes continuam pendentes.

**Commit privilegiado e rastreado de imagem XEX (21/12/2026):** o loader não copia mais a imagem final diretamente em `guest_memory.raw_bytes()`. Após o preflight e a resolução dos imports, usa `PhysicalMemory::write_backing()`, que verifica limites físicos, registra uma geração de escrita e deliberadamente ignora permissões guest (o loader publica as permissões mapeadas depois da cópia). O teste verifica escrita em página guest somente-leitura, bytes copiados, incremento de geração e rejeição fora dos limites. CPU, barramento, serviços de kernel e writeback GPU já passam por `PhysicalMemory::write()` nos caminhos inspecionados. Acesso mutável genérico via `raw_bytes()` ainda existe e continua fora da geração; não há garantia de cobertura total nem cache HTAB habilitada. Testes/build ainda não executados nesta sessão.

**Geração de escritas físicas rastreadas (21/12/2026):** `PhysicalMemory::write_generation()` expõe uma geração diagnóstica incrementada após cada escrita não vazia bem-sucedida via `write()` e após restauração válida de snapshot. Escritas rejeitadas não avançam a geração. O teste também comprova explicitamente que mutações via `raw_bytes()` não são rastreadas. Portanto, esta geração ainda NÃO pode ser usada como token completo de invalidação HTAB/cache: é um primeiro instrumento para caminhos que passam pela API de escrita, não uma garantia de coerência global. O barramento de CPU utiliza `PhysicalMemory::write()`; ainda é necessária auditoria de todos os caminhos DMA, loader, testes e APIs que conservam acesso mutável direto. A geração não é atômica e não torna a RAM thread-safe.

**Coerência de PTE e escrita direta (21/12/2026):** a auditoria confirmou que `PhysicalMemory::raw_bytes()` expõe um `span<uint8_t>` mutável e que a restauração de snapshot também copia bytes diretamente. Portanto, um contador de geração incrementado somente por `PhysicalMemory::write()` não seria suficiente para invalidar uma futura cache HTAB. Foi adicionada regressão que altera PTE1 diretamente por `raw_bytes()` (novo RPN e bits R/C) e confirma que um novo walk observa o endereço físico atualizado e mantém PP. Por segurança, não foi adicionada cache HTAB nem se declarou invalidação completa; o próximo passo estrutural é reduzir/remover as vias de mutação não rastreada ou introduzir uma interface explícita de escrita guest que cubra CPU, DMA, loaders e restore.

**Correção da telemetria HTAB (21/12/2026):** os contadores agora usam atomics relaxed para evitar data race entre consultas concorrentes e contam cada leitura PTE0/PTE1 imediatamente antes da tentativa correspondente. Se a primeira leitura falhar, `pte_words_read` aumenta apenas uma vez; não contabiliza a segunda leitura não executada. Os testes cobrem esse caso com permissões físicas de leitura removidas da página HTAB. Isso melhora a confiabilidade dos diagnósticos, mas não adiciona cache nem mede tempo/ciclos. Testes ainda não compilados/executados.

**Telemetria do custo de walk HTAB (21/12/2026):** `PowerPcHashedPageTable` agora expõe `LookupCounters` com total de lookups, grupos varridos, slots PTE examinados e palavras PTE de 32 bits lidas. Os contadores permitem medir o custo estrutural do walk primário/secundário sem inserir relógios no caminho crítico. São contadores diagnósticos, não ciclos/tempo, e ainda não existe cache HTAB. O incremento é estado mutável em método const e não é sincronizado; usar sob o mesmo modelo de thread que executa a MMU. Testes adicionados para o custo de um hit primário no primeiro slot seguido de miss completo primário/secundário (2 lookups, 3 grupos, 17 slots, 34 palavras), além de reset. Testes ainda não compilados/executados.

**Barramento RAM CPU/GPU — acesso direto a DWORD big-endian (21/12/2026):** `PhysicalMemory` agora oferece `read_u32_be` e `write_u32_be`, com validação de faixa e permissões em uma única operação, sem criar array temporário de quatro bytes nem copiar por `span`. Os callbacks de leitura/escrita do GPU e o writeback do ring buffer usam esses acessores, mantendo a leitura no mesmo armazenamento físico usado pelo CPU. A escrita continua incrementando `write_generation`; leituras e escritas negadas não alteram a geração. Testes de endian, coerência de leitura após escrita, permissões e cruzamento de limite foram adicionados; o teste integrado XenonCore também verifica que a RAM lida pela CPU observa os dois DWORDs contíguos escritos por PM4_MEM_WRITE. Execução/build ainda não confirmados.

# Plano de desenvolvimento por subsistema — Onix360

Este documento organiza o desenvolvimento em frentes paralelas. Uma frente só muda para **implementada** quando o código correspondente existe; só muda para **validada** depois de build/teste executado e evidenciado. Nenhuma etapa abaixo implica compatibilidade com jogos.


### Import thunk address validation

- Kernel import dispatch now rejects guest PCs above the Xenon 32-bit virtual
  address range before looking up a thunk. This prevents a malformed 64-bit PC
  from being truncated into an unrelated valid kernel import and invoking it.
- A regression case supplies a high 64-bit address whose low 32 bits match a
  registered thunk and checks that dispatch is rejected without changing the
  guest register state.
- The source and test are committed; execution/build validation still depends
  on CI or a local toolchain run.


### Xenon FPU — FCTIW/FCTIWZ operand decode

- Corrected the source operand for FCTIW and FCTIWZ to read FRB (instruction
  bits 11–15), rather than FRA (bits 16–20).
- Updated regression encodings to place the actual source in FRB and set FRA
  to a different register value, so the test detects accidental FRA reads.
- This is a source-level correction plus test coverage; build and test execution
  have not yet been confirmed.

### Kernel scheduler — save-state clock invariant

- Scheduler snapshot restoration now rejects cycle remainders outside
  `[0, 319]`, matching the 320 guest-instruction ticks per 100 ns clock unit.
- Invalid snapshots are rejected before live scheduler state is replaced;
  valid remainders are restored unchanged instead of silently applying modulo.
- Regression coverage checks rejection and preservation of the running state.
- Source and test changes are recorded; execution/build remain unconfirmed.

### GPU Xenos — limite uniforme do stream PM4

- The memory-aware primary/secondary stream overload now applies the same
  1,048,576-DWORD (4 MiB) primary-stream ceiling as the memory-less overload.
- Oversized input is rejected before packet decoding or guest-memory callbacks.
- Regression coverage submits one DWORD above the limit and verifies that the
  read callback is never invoked.
- Code and test are committed; build and test execution remain unconfirmed.

### Kernel — limite de capacidade em tempo de execução

- O construtor do scheduler agora limita a capacidade solicitada a
  `maximum_capacity` (4096), evitando que uma configuração ou chamada interna
  crie uma tabela de threads sem limite explícito.
- A capacidade efetiva fica consultável para diagnóstico e testes.
- Regressões cobrem solicitação acima do máximo e capacidade zero.
- Testes escritos; execução e build ainda não confirmados.

### CPU Xenon — exceção de unidade FPU indisponível no core

- O interpretador já distinguia `FloatingPointUnavailable`, mas o despacho do
  `XenonCore` não tinha um caso específico e acabava tratando a condição como
  instrução não suportada/program exception.
- O core agora entrega o vetor Xenon `0x800`, preservando o destino FPR quando
  a instrução não pode executar.
- Regressão verifica vetor, PC, estado de exceção e preservação do registrador.
- Teste escrito; build e execução ainda não confirmados.

### Kernel — cancelamento de timeout em desbloqueio

- `unblock()` agora cancela o temporizador pendente da thread depois que
  consegue enfileirá-la para execução. Se a alocação da fila falhar, o estado
  bloqueado e o timer permanecem intactos.
- Isso evita que um timeout antigo acorde uma thread que foi liberada por
  sincronização e posteriormente bloqueada novamente.
- Regressão cobre: espera temporizada, desbloqueio antecipado, novo bloqueio e
  avanço do relógio além do prazo antigo.
- Teste escrito; execução e build ainda não confirmados.

### Memória/MMU — overflow na instalação em lote de páginas

- `AddressSpace::map_pages()` agora verifica se a quantidade solicitada cabe em
  `vector::max_size()` antes de somar tamanhos e reservar capacidade.
- Isso impede que um overflow na soma faça a reserva ficar menor que o lote e
  permita uma falha de alocação depois de parte dos mapeamentos já ter sido
  instalada.
- A correção é defensiva; não representa validação de MMU Xenon completa nem
  substitui testes de integração. Build e execução da suíte permanecem sem
  confirmação.

### GPU Xenos / MMU — submissão do stream primário

- Adicionado teste de integração para confirmar que o buffer PM4 primário
  submetido pela CPU é lido pelo endereço virtual do convidado através da MMU.
- O teste também cobre rejeição quando a página permite escrita, mas não leitura.
- Os callbacks de DMA usados por indirect buffers e pelo ring buffer continuam
  sendo endereços físicos de dispositivo; não devem receber tradução da MMU da
  CPU automaticamente. Essa distinção evita tratar endereços físicos de DMA como
  endereços efetivos PowerPC.
- Testes foram adicionados, mas a execução e o build ainda não estão confirmados.

### Kernel — wake de thread com timeout e status NT

- `wake_timed_or_blocked()` agora delega primeiro a publicação na fila Ready para
  `unblock()`, que só cancela o timer depois de inserir a thread com sucesso.
- O status NT solicitado é gravado no contexto depois do desbloqueio bem-sucedido;
  uma falha de inserção não deve perder antecipadamente o timeout.
- Regressão cobre wake de objeto com timeout, status de sucesso no contexto,
  remoção do deadline antigo e observação do status após novo dispatch.
- Código e teste foram registrados; build e execução ainda não foram confirmados.

### GPU Xenos — registradores CP de interrupção

- Índices `CP_INT_CNTL`, `CP_INT_STATUS` e `CP_INT_ACK` conferidos na
  tabela de registradores Xenos do Xenia.
- Posições de bits RB, IB1, IB2, IB error, protected-mode error, opcode error,
  T0 packet in IB e software interrupt conferidas nas unions públicas
  `CP_INT_CNTL`, `CP_INT_STATUS` e `CP_INT_ACK` do cabeçalho Yamato 10/22.
- Implementado o ciclo básico: `CP_INT_CNTL` retém somente bits de máscara
  conhecidos; `CP_INT_STATUS` é produzido internamente e ignora escrita do
  guest; `CP_INT_ACK` limpa somente os bits selecionados de status da GPU.
  A API `raise_cp_interrupt(bits)` permite que fontes modeladas levantem
  status; uma fonte mascarada permanece registrada e, se sua máscara for
  habilitada depois, solicita a IRQ pela ponte com XenonCore.
- Escrever `CP_INT_ACK` não limpa o latch de IRQ externa do Xenon. O
  acknowledge da fonte no command processor e o reconhecimento da exceção
  externa pelo CPU são estados independentes.
- A semântica de ACK tem evidência adicional em driver Yamato público que lê
  `CP_INT_STATUS`, filtra bits conhecidos e escreve o valor em
  `REG_CP_INT_ACK`. Isso sustenta o modelo para a família Yamato, mas a
  equivalência exata e as condições de geração de cada fonte no Xenos ainda
  precisam de validação específica.
- Testes escritos para máscaras, status somente leitura, geração de status,
  habilitação tardia de fonte pendente, ACK seletivo com múltiplas fontes,
  preservação do latch externo após ACK, ACK seletivo repetido/idempotente,
  descarte de bits de fonte desconhecidos, ACK por DWORD e escritas parciais
  big-endian. O latch de entrega ao XenonCore foi documentado separadamente
  do status/máscara das fontes CP. Build e execução ainda não confirmados.


### Integração XenonCore ↔ Xenos — ponte explícita de IRQ

- `XenosCommandProcessor` agora expõe um callback explícito de solicitação
  de interrupção, ligado por `XenonCore` ao latch de interrupção externa
  PowerPC (`request_external_interrupt()`).
- A regressão verifica a solicitação pela ponte, a retenção com `MSR[EE]`
  desabilitado e a entrega no limite da próxima instrução quando habilitado,
  usando o vetor externo `0x500`.
- Esta entrega estabelece a infraestrutura de encaminhamento, não a origem
  arquitetural da IRQ: nenhum opcode PM4 foi associado automaticamente ao
  callback. O roteamento de eventos/registradores de interrupção Xenos ainda
  precisa ser especificado e validado.
- Testes escritos; build e execução permanecem sem confirmação.

### Integração XenonCore ↔ Xenos — conclusão PM4_EVENT_WRITE_SHD

- Adicionada regressão ponta a ponta para submeter `PM4_EVENT_WRITE_SHD`
  pela CPU, executar o evento no Xenos e verificar o DWORD de conclusão na
  RAM física.
- O teste também verifica que esse evento, na semântica atualmente modelada,
  não gera por si só uma IRQ externa Xenon.
- Isso evita confundir writeback de conclusão com sinalização de interrupção.
  A ligação de IRQ da GPU permanece pendente de especificação e testes
  próprios; build e execução desta regressão ainda não foram confirmados.

### Integração XenonCore ↔ Xenos — teste de writeback físico PM4

- Foi adicionada uma regressão de integração que submete `PM4_MEM_WRITE`
  por `XenonCore::execute_gpu_command_buffer` e lê o DWORD resultante
  diretamente da RAM física.
- O teste cobre o percurso CPU → buffer PM4 → processador Xenos → callback
  de escrita física → RAM, incluindo a ordem big-endian do DWORD.
- Isso comprova cobertura de teste no código-fonte; a execução do teste e
  qualquer build ainda precisam ser confirmadas. Não representa IRQ de GPU
  nem compatibilidade de jogos.

### GPU Xenos — validação transacional do intervalo de PM4_MEM_WRITE

- `PM4_MEM_WRITE` agora valida o endereço final de todo o payload antes de chamar
  o callback de escrita física.
- Um pacote que ultrapassa `0xFFFFFFFF` é rejeitado sem gravar os DWORDs
  anteriores; uma escrita isolada no último endereço alinhado continua válida.
- Foram adicionadas regressões para ambos os casos. Build e execução dos testes
  ainda não foram confirmados.

### GPU Xenos — reutilização do staging de PM4_LOAD_ALU_CONSTANT

- A leitura DMA de constantes ALU agora reutiliza um vetor persistente do
  command processor, evitando alocação temporária em cada pacote.
- O vetor participa da telemetria de memória reservada/usada.
- A atualização dos registradores continua transacional: todos os DWORDs são
  lidos antes de qualquer destino ser alterado; falha de leitura limpa o
  tamanho lógico e mantém a capacidade para uma nova tentativa.
- Teste adicionado para cópia, repetição sem crescimento da capacidade e
  preservação do estado em falha. Execução/build ainda não confirmados.

## Estado de referência

- Versão oficial: v0.1b.
- Progresso global confiável: 12% (índice de acompanhamento já estabelecido; não recalcular por commits isolados).
- Jogos comerciais com boot/gameplay comprovado: 0.
- PR de desenvolvimento: #49, aberto e em rascunho.
- Builds e testes do head atual: não confirmados nesta atualização.
- PS2: removido da matriz de plataformas.
- Windows x64: baseline sem AVX/AVX2; não habilitar `-march=native`.

## Frentes simultâneas

### 1. CPU Xenon / PowerPC

**Base existente:** interpretador PowerPC, estado Xenon, exceções, barramento de memória, instruções vetoriais em subconjuntos e execução em lotes.

**Auditoria de alocações (21/12/2026):** o caminho de uma instrução no interpretador (`execute`, `fetch_virtual_instruction` e entrega de exceções) usa estado fixo e um buffer local de 4 bytes; não há `std::vector` nem alocação dinâmica explícita nesse caminho. O laço limitado de execução já existe em `XenonCore::run`. Portanto, não foi introduzido um segundo executor em lote redundante nem declarada uma redução de alocações/pausas sem medição. O próximo passo correto é instrumentar `step()`, tradução de endereços e callbacks de memória para localizar custos reais antes de otimizar.

**Instrumentação CPU/MMU (21/12/2026):** `XenonCore` agora expõe contadores acumulativos e resetáveis, sem buffers ou alocações dinâmicas: chamadas a `step()`, leituras/escritas de dados do guest, buscas de instrução e solicitações de tradução MMU feitas pelos callbacks do interpretador. O teste do caminho HTAB verifica que uma instrução executada gera uma busca e uma tradução, sem confundir isso com leitura/escrita de dados. Um segundo teste cobre um `lwz` e um `stw`, conferindo separadamente duas buscas de instrução, uma leitura e uma escrita de dados. Os contadores são instrumentação de volume, não medem tempo, alocações do heap, cache misses ou stalls; ainda é necessário executar a suíte e adicionar workload de carga/armazenamento sob MMU.

**Auditoria da HTAB e coerência de PTE (21/12/2026):** a cache de 32 entradas de `AddressSpace` cobre somente os mapeamentos explícitos dessa classe; ela não acelera `PowerPcHashedPageTable`. O caminho HTAB ainda percorre os grupos primário/secundário e lê PTE0/PTE1 da RAM em cada tradução. Isso preserva visibilidade imediata de alterações feitas pelo guest, mas mantém o custo de duas buscas no grupo e leituras de memória por acesso. Não foi adicionada uma cache HTAB ainda: `PhysicalMemory::raw_bytes()` expõe um span mutável que permite alterar PTEs sem passar por `write()`, então uma geração incrementada apenas em `write()` não seria uma invalidação correta. Além disso, `mark_access()` atualiza os bits R/C no PTE1 e a cache teria de preservar a semântica de PP/key por segmento e acesso (read/write/execute). Próximo passo seguro: centralizar todas as mutações de RAM/HTAB, remover ou encapsular o acesso mutável bruto, e só então implementar cache com chave VSID+VPN+modo de acesso e invalidação coerente. Até isso existir, manter o walk direto é mais correto que introduzir uma cache potencialmente obsoleta.

**Próximas entregas:**
1. Auditar a cobertura da ISA por família (integer, branch, load/store, SPR/MSR, floating-point, VMX).
2. Criar testes de referência por instrução, incluindo flags CR/XER, overflow, carry, alinhamento e exceções.
3. Fechar semântica de exceções e retorno de interrupção antes de ampliar instruções privilegiadas.
4. Medir custo por instrução e custo de fetch/memória; só então introduzir cache de decodificação ou blocos traduzidos.
5. Manter fallback interpretado e baseline SSE2; nenhuma dependência de AVX/AVX2.

**Critério de conclusão:** instruções implementadas com testes determinísticos, exceções corretas e resultados comparados a vetores de referência. Não contar instruções apenas declaradas ou parcialmente decodificadas.

**Cache de tradução de páginas (21/12/2026):** `AddressSpace` recebeu uma cache software direct-mapped fixa de 32 entradas para páginas de 4 KiB. Após o primeiro lookup, traduções repetidas da mesma VPN podem evitar a varredura linear do vetor de mapeamentos. A cache guarda VPN, PPN e permissões; BATs continuam tendo prioridade. Mapeamento/remapeamento, proteção, unmap, flush, BAT e restauração de snapshot invalidam as entradas. Contadores atômicos de hits/misses permitem verificar o reaproveitamento sem alocar memória por acesso; slots usam sequência atômica para evitar corridas entre lookups somente de leitura em threads diferentes. Os testes adicionados cobrem hit, remap, alteração de permissões, unmap, flush, snapshot e prioridade de BAT. **Ainda não há compilação, execução de testes nem benchmark**, portanto não há ganho de desempenho quantificado; mutações concorrentes da tabela continuam exigindo sincronização externa, como já exigia o vetor de mapeamentos.

### 2. GPU Xenos

**Ring PM4 — orçamento agregado de buffers indiretos (21/12/2026):** o limite de 1.048.576 DWORDs agora é compartilhado por todos os pacotes IB processados durante uma chamada de serviço do ring buffer. Antes, o contador era reiniciado a cada pacote superior, permitindo que vários IBs irmãos ultrapassassem o limite individual sem ultrapassar o limite por chamada. Foi adicionada regressão com dois IBs: o primeiro consome 600.000 DWORDs e o segundo solicita 500.000; a expectativa é rejeitar o segundo antes de qualquer leitura de seu conteúdo, mantendo RPTR no pacote rejeitado. Teste escrito; build e execução ainda não confirmados.

**Retomada de WAIT_REG_MEM no ring buffer (21/12/2026):** adicionada regressão que submete um pacote de espera com condição inicialmente falsa, verifica `wait_pending` e RPTR estacionado no início do pacote e, após a memória guest satisfazer a comparação, verifica retomada e consumo único do pacote. Isso cobre a retomada síncrona entre chamadas de serviço do ring; não implementa espera bloqueante no host, scheduler assíncrono ou sincronização de múltiplas filas. Teste escrito; build e execução ainda não confirmados.\n\n**Sequência diagnóstica de conclusão EVENT_WRITE_SHD (21/12/2026):** o `XenosCommandProcessor` expõe `event_write_completion_count()`, incrementado somente depois que a escrita do DWORD de conclusão retorna sucesso; falhas de endereço físico não avançam a sequência. O valor também é incluído nos snapshots e restaurado junto com o estado do CP. Foi adicionado teste integrado para conclusão bem-sucedida e endereço fora da RAM. Este contador é telemetria de conclusão do modelo, não uma fence de hardware, não garante conclusão de todas as filas e não gera IRQ automaticamente. Build e execução ainda não confirmados.

**Leitura DMA Xenos de constantes em lote (21/12/2026):** `PhysicalMemory::read_u32_be()` lê uma faixa contígua de DWORDs em big-endian após validar o intervalo físico e as permissões de todas as páginas; em falha, não publica valores parciais no buffer de destino. `PM4_LOAD_ALU_CONSTANT` agora prefere um callback de leitura em lote, mantendo o callback DWORD como compatibilidade. `XenonCore` conecta o callback diretamente à RAM física, reduzindo chamadas de leitura por palavra para uma validação/cópia por faixa. Testes adicionados cobrem ordem big-endian, limite físico, leitura cruzando páginas e rejeição sem alteração parcial do buffer. Build e execução ainda não confirmados.

**Escrita DMA Xenos atômica por intervalo (21/12/2026):** `PhysicalMemory::write_u32_be()` valida o intervalo físico completo e as permissões de todas as páginas antes de publicar qualquer DWORD, grava em big-endian e incrementa a geração uma única vez por intervalo. `XenosCommandProcessor` aceita callback de escrita em lote; `XenonCore` liga `PM4_MEM_WRITE` a esse caminho atômico, mantendo o callback DWORD para eventos e compatibilidade de consumidores isolados. Testes adicionados cobrem escrita válida, limite físico, página seguinte sem permissão e submissão PM4 que cruza o fim da RAM, verificando que o último DWORD válido não é alterado. Build e execução ainda não confirmados.

**Falha de leitura em DMA de constantes Xenos (21/12/2026):** adicionado teste integrado em `XenonCore` que submete `PM4_LOAD_ALU_CONSTANT` apontando para endereço físico fora da RAM. A submissão deve falhar e preservar o registrador de destino previamente carregado. O caminho de carga já lê e prepara os valores antes de publicar as constantes, evitando atualização parcial quando a leitura falha. Teste escrito; compilação e execução ainda não confirmadas.

**Visibilidade bidirecional Xenon↔Xenos (21/12/2026):** os testes integrados agora verificam os dois sentidos no mesmo `PhysicalMemory`: após `PM4_MEM_WRITE`, `XenonCore::read_guest()` lê imediatamente os bytes escritos pela GPU; no sentido inverso, `XenonCore::write_guest()` grava quatro constantes e `PM4_LOAD_ALU_CONSTANT` as consome pelo callback de leitura física da GPU. Isso cobre visibilidade funcional imediata nos caminhos de RAM compartilhada atualmente síncronos, não prova coerência de caches de hardware, execução concorrente, barreiras/fences nem DMA assíncrono. Testes adicionados, ainda sem build/execução confirmados.

**DMA Xenos e geração de escrita da RAM (21/12/2026):** a ponte de `PM4_MEM_WRITE` e `PM4_EVENT_WRITE_SHD` no `XenonCore` já escreve por `PhysicalMemory::write()`, portanto atualiza `write_generation()` em vez de modificar o backing store por uma visão mutável. Foram adicionadas verificações de integração que distinguem a escrita do buffer de comandos e a escrita DMA de conclusão, esperando dois incrementos por submissão. Isso confirma o caminho de escrita física implementado, mas não estabelece coerência de caches de CPU/GPU nem invalidação de TLB/HTAB. Testes escritos; build/execução não confirmados.

**APCs pendentes/ativos no save state do kernel (22/12/2026):** o snapshot de `KernelRuntime` agora inclui a lista de threads em espera alertável, filas FIFO de APCs normais pendentes e continuações de APCs já despachadas. A restauração valida referências de thread, estado de bloqueio/execução e alinhamento/endereço da rotina antes do commit; cópias dos containers são preparadas antes de substituir o estado ativo. Testes cobrem captura/restauração de rotina e argumentos de APC pendente, rejeição de fila ligada a thread inexistente e restauração de APC ativo com retomada da continuação pelo sentinel de retorno. **Limites:** não cobre APCs especiais/kernel, callbacks host arbitrários nem a entrega/executação completa da rotina no Xbox 360 real; ainda falta integração com restore global do Xenon. Build e execução não confirmados.

**Commit transacional do snapshot do KernelRuntime (22/12/2026):** `restore_snapshot()` agora constrói cópias temporárias de todos os mapas/conjuntos de objetos guest e seções críticas antes de substituir scheduler/sincronização. Falha de alocação ao preparar esses containers retorna `false` antes de tocar o estado vivo; após a validação, os containers são publicados com `swap`, evitando alocações nessa fase final. Regressão amplia a rejeição de snapshot inválido para comparar também contadores e filas de espera/concessão do semáforo, além do número de threads. **Limite restante:** isso torna transacional o commit coberto dentro de `KernelRuntime`, mas não torna `XenonCore::restore_snapshot()` globalmente atômico entre RAM, GPU e kernel; o snapshot de kernel também ainda não inclui todos os recursos host/guest em runtime (por exemplo APCs ativos/pendentes, stacks e alocações guest, filesystem e bindings de serviços). Build e execução não confirmados.

**APC ativo no snapshot global Xenon (22/12/2026):** adicionada regressão integrada que prepara uma thread guest em execução, constrói um checkpoint global CPU/RAM/MMU/GPU/kernel com uma continuação de APC ativo e restaura a máquina. O teste confirma que o PC aponta para a rotina de APC após o restore e que `complete_guest_apc()` devolve o PC e GPR3 à continuação salva. Isso conecta a persistência de APC ao caminho de snapshot global existente. O caso usa um snapshot válido preparado pelo teste; não prova ainda o ciclo completo de espera alertável, despacho guest real e retorno via instrução guest `blr`, nem torna o restore global atomicamente transacional. Teste escrito; build e execução não confirmados.\n\n**Restauração coordenada da IRQ GPU→CPU (22/12/2026):** corrigida a ordem de reconciliação em `XenonCore::restore_snapshot()`: a GPU restaura o latch e reapresenta sua solicitação pelo callback host, mas a atribuição posterior do contexto CPU substituía essa solicitação. Após instalar o estado CPU salvo, o core agora reapresenta a IRQ quando o snapshot GPU contém a linha habilitada e pendente. Teste integrado captura a IRQ CP, limpa o estado vivo, restaura o snapshot completo CPU/RAM/MMU/GPU e confirma que a CPU recebe a interrupção no vetor externo 0x500. Isso valida o caso coberto, não toda a atomicidade transacional do restore diante de falhas de alocação ou falhas de dispositivo após a validação. Build e execução ainda não confirmados.\n\n**Snapshot das interrupções GPU→Xenon (22/12/2026):** o snapshot do command processor agora preserva também o estado do latch externo de IRQ (interrupt_enabled/interrupt_pending), além dos registradores CP_INT_CNTL/STATUS/ACK já incluídos no banco de registradores. Na restauração, o callback host não é serializado; se a ponte estiver habilitada e pendente, a solicitação é reapresentada ao callback atualmente conectado. Teste adicionado para capturar uma fonte pendente, limpar o estado ativo, restaurar e verificar máscara, status e latch. Isso cobre a persistência do estado lógico no CP, mas não salva o estado CPU/MSR/SRR nem prova compatibilidade de save state completo da máquina. Build e execução ainda não confirmados.\n\n**Interrupções CP Xenos (21/12/2026):** o mapa MMIO e os campos CP_INT_CNTL/STATUS/ACK foram implementados com base na tabela Xenos do Xenia e definições Yamato públicas. O ACK limpa somente o status da GPU; não apaga o latch externo Xenon, que deve ser reconhecido pelo caminho de exceção do CPU. Fontes mascaradas mantêm status e são encaminhadas quando habilitadas posteriormente. As condições de geração de cada fonte e a equivalência exata com Xenos físico continuam sem validação. Testes escritos; build e execução ainda não confirmados.


**Base existente:** parser PM4 limitado, command processor, framebuffer por software, pipeline de vértices, texturas, ALU e subconjuntos de control-flow nativo, buffers temporários reutilizáveis e limites de memória.

**Rasterização interpolada (21/12/2026):** o setup de arestas por linha mantém a convenção top-left também no caminho de triângulos interpolados. As três arestas são avaliadas diretamente antes da normalização dos pesos, evitando que o cálculo `1-w0-w1` altere a propriedade de borda compartilhada. Foram acrescentados testes com dois triângulos interpolados adjacentes, verificando propriedade única da diagonal, cobertura interna e estabilidade quando o segundo triângulo chega com winding invertido. Testes escritos; build/execução ainda não confirmados.

**Próximas entregas:**
1. Fortalecer testes de buffers indiretos aninhados e pressão agregada de staging.
2. Fechar semântica PM4 de forma opcode a opcode, distinguindo comandos nativos de extensões Onix360.
3. Completar vertex/pixel shader: fluxo, predicados, loops, fetch, exports e constantes.
4. Melhorar rasterização, clipping, depth/stencil, blending, formatos e sincronização.
5. Definir backend acelerado somente após conformidade do caminho de referência por software.

**Critério de conclusão:** testes de conformidade por opcode/estágio, imagens de referência e ausência de regressões no backend software. Carregar shader ou processar PM4 não significa renderização correta de um jogo.

### 3. Kernel Xbox 360 / XAM

**Base existente:** runtime de kernel, resolução de imports, heap, objetos, sincronização, threads cooperativas, timers/APCs e alguns serviços XAM.

**Próximas entregas:**
1. Construir inventário de exports por biblioteca/ordinal com fonte e estado (implementado, stub, desconhecido).
2. Implementar serviços de memória virtual, objetos, eventos, semáforos, mutexes e threads com status NT coerente.
3. Testar concorrência lógica, bloqueio/desbloqueio, timeout, APC e encerramento sob falhas de alocação.
4. Ampliar XAM para input, áudio, vídeo e serviços de perfil apenas com contratos documentados.
5. Garantir que imports desconhecidos falhem explicitamente; não retornar sucesso fictício.

**Critério de conclusão:** testes por ordinal/serviço, parâmetros inválidos, estados de erro e integração com o scheduler. Uma tabela de exports não equivale a serviços implementados.

### 4. Memória, MMU e DMA

**Base existente:** RAM física, permissões por página, address space, BATs, hashed page table e integração de tradução ao interpretador.

**Próximas entregas:**
1. Auditar alinhamento, overflow, acessos cruzando páginas e permissões read/write/execute.
2. Completar TLB/invalidação e coerência com SDR1, segment registers e PTE.
3. Testar DMA e leituras/escritas de GPU contra limites físicos e falhas de página.
4. Distinguir RAM guest, heap do kernel, buffers host, caches e recursos GPU na telemetria.
5. Adicionar testes de pressão e falhas de alocação sem descartar estado guest válido.

**Critério de conclusão:** testes de tradução e permissões em múltiplas páginas, invalidação observável e DMA limitado sem corrupção.

### 5. Sistema, runtime e integração

**Próximas entregas:**
1. Consolidar ciclo de boot XEX, loader, imports, thread inicial e entrada de execução.
2. Verificar sincronização entre CPU, kernel, GPU, áudio e input.
3. Implementar save/load state transacional para todos os subsistemas necessários.
4. Criar probes reproduzíveis e logs com PC, instrução, import, falha e estado do GPU.
5. Separar claramente teste de unidade, teste de integração, boot de homebrew e gameplay comercial.

**Critério de conclusão:** testes de integração repetíveis e recuperação de falhas sem estado parcialmente instalado.

### 6. Portabilidade e builds

- Windows x64 Intel/AMD: baseline SSE2, sem AVX/AVX2.
- Linux x64: mesma baseline de CPU.
- Windows/Linux ARM64 e Android ARM64: backend e toolchain próprios.
- iOS/iPadOS ARM64: avaliar restrições de plataforma e empacotamento.
- PlayStation 3: alvo separado; executa o emulador de Xbox 360 no PS3, não jogos de PS3.
- PS2: fora do escopo.

Cada alvo só será marcado como disponível após toolchain, build, testes e artefato daquele alvo passarem em CI. Presença na matriz não é prova de port funcional.

## Ordem de trabalho imediata

1. **CPU:** matriz de instruções e testes de exceções/flags.
2. **GPU:** testes de pressão em buffers indiretos aninhados e limites de staging.
3. **Kernel:** testes de ciclo de vida de threads, timers e falhas de alocação.
4. **Memória:** testes de acesso cruzando páginas, permissões e overflow.
5. **Integração:** executar a suíte completa no CI Windows/Linux e registrar resultados por commit.

## Regra de progresso

- Código implementado, testes escritos, testes executados, build executado e compatibilidade de jogo são métricas distintas.
- A porcentagem de implementação é um índice ponderado por subsistema, registrado no README e na matriz. Só muda quando a auditoria de código altera a estimativa de um subsistema; documentação/commits isolados não geram avanço artificial.
- O índice estimado de implementação é distinto da aceitação formal (0/67 nesta auditoria), dos testes escritos/executados, dos builds e da compatibilidade por jogo.
- Não promover versão por documentação ou commits isolados; versão só avança após marco funcional integrado e validado.
- Não declarar build/teste/CI concluído sem resultado verificável.
- Não declarar jogo funcional sem evidência específica de boot e gameplay.

### GPU Xenos — retry do writeback do RPTR do ring buffer

- Adicionada regressão para a falha transitória da escrita do read pointer do
  ring buffer na memória do convidado: o primeiro writeback falha depois que
  o pacote já foi consumido; a chamada seguinte deve publicar o RPTR pendente
  sem reler nem executar novamente o pacote.
- O teste conta as leituras do ring e as tentativas de writeback para detectar
  replay acidental e confirmar a publicação do índice final.
- Código de teste registrado; build e execução ainda não confirmados.

### GPU Xenos — evento concluído antes da publicação do RPTR

- Adicionada regressão integrada de ring buffer com `EVENT_WRITE_SHD`: a
  escrita DMA de conclusão e o contador diagnóstico são confirmados uma vez,
  mesmo quando a publicação posterior do RPTR falha.
- A chamada seguinte deve publicar o RPTR já avançado sem reler o pacote,
  repetir a escrita do evento ou incrementar novamente a sequência.
- Isso documenta a ordem atualmente implementada: despacho síncrono do pacote,
  avanço interno do RPTR e, depois, publicação do RPTR em memória guest.
  Não representa fence de hardware, interrupção entregue nem execução GPU
  assíncrona.
- Teste adicionado; compilação e execução ainda não confirmadas.

**Restauração transacional do framebuffer (23/12/2026):** `XenosFramebuffer::restore_snapshot()` agora copia pixels, front buffer e depth buffer para vetores temporários e só publica o conjunto por `swap` depois que todas as alocações terminam. Uma falha de alocação durante a preparação retorna `false` sem misturar buffers antigos e novos. A regressão verifica rejeição de snapshot estruturalmente inválido preservando dimensões e pixels e restauração válida. **Limite:** o teste não injeta falha real do alocador; esta melhoria torna transacional apenas a restauração interna do framebuffer. O restore global CPU/RAM/kernel/GPU ainda pode falhar entre commits de subsistemas e continua não atômico. Teste escrito; build e execução não confirmados.

**Publicação pré-validada do estado do KernelRuntime no restore Xenon (23/12/2026):** `XenonCore::restore_snapshot()` agora restaura o snapshot do kernel uma única vez em uma instância temporária. Depois que a validação termina e a RAM é restaurada, `swap_snapshot_state()` publica scheduler, sincronização, objetos guest, filas de espera e estado de APC por trocas sem reconstruir os containers; registries de serviços, callbacks host, heaps e bindings de memória permanecem no runtime ativo. Isso remove a segunda rodada de alocações do kernel durante o commit global. **Limite:** GPU ainda é restaurada novamente no objeto ativo e pode alocar; RAM/MMU/GPU/kernel ainda não formam uma transação global completa. O teste integrado de APC global existente cobre a continuidade funcional, mas não foi executado. Build e testes não confirmados.


GPU snapshot publication now swaps only staged guest-visible Xenos state while retaining live host callback wiring. The swap deliberately does not dispatch a pending IRQ; XenonCore reconciles the restored line only after publishing the saved CPU context, avoiding host callbacks during a partially committed machine restore. Regression coverage was added for callback preservation and deferred delivery; it has not yet been compiled or executed.


Physical RAM snapshot publication now uses `PhysicalMemory::swap_snapshot_state`: validated bytes, page permissions, and write-generation metadata are exchanged without allocation while preserving the RAM object's address (and therefore host callback bindings). `XenonCore::restore_snapshot` stages the full RAM image and publishes it by swap before the already-staged kernel/GPU/MMU/CPU state. The physical-memory swap regression is written but has not been compiled or executed. This improves failure safety after commit begins; it does not provide thread-level atomic visibility to concurrent observers.


A global-restore regression now corrupts the staged PowerPC hashed-page-table configuration after changing a staged RAM byte. It asserts that the rejected restore leaves live CPU state, RAM contents, and the active software MMU translation intact. This covers the validation-failure boundary after RAM and AddressSpace staging but before publication. The test is authored only; it has not been compiled or run. The generic PowerPC HTAB remains experimental and is not evidence of Xbox 360 hypervisor/MMU compatibility.
