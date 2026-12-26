# Auditoria de implementação — 22/12/2026

- **Versão oficial:** v0.1b; sem promoção nesta auditoria.
- **Índice estimado de implementação:** **34,2%**, calculado por média ponderada dos dez subsistemas documentados no README. Pesos: CPU 15, XEX/inicialização 10, discos/content 8, kernel/XAM 12, GPU 20, áudio/entrada 6, save states 8, interface/biblioteca 6, memória/desempenho 7, integração/plataformas 8.
- **Estimativas por subsistema:** CPU 28%; XEX/inicialização 42%; discos/content 30%; kernel/XAM 36%; GPU 32%; áudio/entrada 30%; save states 28%; interface/biblioteca 55%; memória/desempenho 42%; integração/plataformas 30%.
- **Interpretação:** estimativa de amplitude de código parcialmente implementado, não taxa de conclusão de requisitos, não taxa de testes e não compatibilidade. As notas são provisórias e serão recalibradas após auditoria funcional de cada subsistema.
- **Aceitação formal:** 0/67 critérios aceitos. A aceitação continua exigindo as portas cumulativas abaixo e não é inferida pelo índice de implementação.
- **Execução de jogos Xbox 360 comprovada:** 0 títulos.
- **Save state global — APC ativo:** teste integrado adicionado em `tests/xenon_core_tests.cpp` para restaurar CPU/RAM/MMU/GPU/KernelRuntime com uma continuação de APC ativo e concluir a retomada do contexto. É cobertura escrita, ainda não executada; não altera a aceitação formal nem o índice estimado nesta rodada.
- **PR #49:** branch de desenvolvimento; nenhum workflow de pull_request foi encontrado para o head consultado; portanto, testes/build dessa branch não são declarados aprovados.
- **Base do inventário:** árvore de código inclui CPU PowerPC/VMX, GPU Xenos e renderers, kernel/scheduler/sincronização, memória/MMU, XEX, ISO, STFS/SVOD, áudio, entrada, UI, biblioteca e state slots. A presença de arquivos e testes não significa subsistema completo.

---

# Atualização de integração — 18/12/2026

- PRs #35–#43 integrados à `main` por squash: correção do campo de shift Xenon; execução transacional de ALU e control-flow Xenos; `STFIWX`; callback de leitura de `WAIT_REG_MEM`; validação de slots HTAB; proteção MSR[FP] para transferências FP indexadas; guardas de overflow do espaço de endereços; regressões de proteção de segmentos e direct-store.
- Cada PR teve CI de Windows e Ubuntu concluída com sucesso antes da integração.
- Commit de integração final na `main`: `b05a501eee4c2fca5f29d203289a95c1a77add64`.
- CI pós-merge da `main`: execução #50339176386 estava `queued` na última consulta. A validação pós-merge e a geração do pacote atualizado continuam pendentes.
- A versão permanece `v0.1b`; nenhum critério da matriz é marcado como aceito apenas pela integração desses PRs. A aceitação formal permanece 0/67 até auditoria específica.
- Nenhum boot ou gameplay de jogo de Xbox 360 foi comprovado por esta rodada.

---

# Matriz de implementação e validação — Onix360

Este documento transforma o escopo geral do emulador em critérios verificáveis. Ele é um plano de engenharia vivo, não uma declaração de que os subsistemas estejam completos.

## Regras de evidência

Cada item deve ser acompanhado separadamente como:
- **Código:** implementação presente e revisada.
- **Build:** compilação concluída na plataforma indicada.
- **Teste automatizado:** teste específico aprovado, com nome e resultado.
- **Referência independente:** comparação com especificação, implementação de referência ou vetor independente.
- **Execução real:** comportamento observado com executável/imagem real, registrando hash, formato, logs e resultado.
- **Compatibilidade:** título testado, versão/região, mídia, configuração, resultado e limitações.

Não converter testes sintéticos em alegações de boot de jogo. Não declarar porcentagem ou versão maior sem marco funcional novo e evidência. Nenhum teste deve depender de ROM/jogo de Xbox 360 distribuído pelo repositório.

## Estado auditado em 08/12/2026

- Branch principal: `main`.
- **Versão oficial atual:** `v0.1b`, em concordância com `README.md`, `include/onix360/version.hpp` e `CMakeLists.txt` (`0.1.0`). A antiga série `v1.0.x` é somente histórico; `v1.0.41b` não é a versão atual. Esta auditoria não promove versão.
- Execução GitHub Actions #48116579492, commit `c5fbcd89e8a05d01de376eef679ff4102cf2afb9`.
- Windows x64: configuração e build aprovadas; diagnóstico de integração Xenon aprovado; 65 testes aprovados, com 1 teste OpenGL 4.6 ignorado pelo ambiente; ZIP portátil criado e enviado.
- Ubuntu: build e etapa de testes concluídas com sucesso. O job não executa empacotamento Windows.
- Artefato Windows: `Onix360-Windows-x64-Portable`, ID `16192729555`, tamanho 990.081 bytes, SHA-256 `9997e4aea5a513b3b76829fb25bbaa644e3f9101924f0365f776ff570b5aca75`.
- A CI comprova somente build, testes automatizados e empacotamento no commit indicado. Não comprova execução ou gameplay de jogos de Xbox 360.
- A aceitação formal permanece **0/67 critérios aceitos (0%)**.
- Percentual global de código implementado permanece **não mensurado**; quantidade de arquivos, commits e testes não serve como substituto.
- Jogos comerciais inicializados e comprovados: **0**.
- O commit desta execução corrige fixtures dos testes de cabeçalhos opcionais XEX duplicados; não altera a versão do produto.

A partir desta auditoria, o relatório separa: (1) código revisado, (2) build por plataforma, (3) testes automatizados, (4) execução real e (5) compatibilidade por jogo. Nenhuma dessas métricas deve ser inferida a partir das demais.

## Matriz de trabalho

### 1. CPU Xenon / PowerPC
- [ ] Inventariar todas as instruções PowerPC usadas por títulos Xbox 360, por grupo primário/XO e variantes.
- [ ] Fechar semântica de GPR, CR, XER, LR, CTR, MSR, SPR e exceções.
- [ ] Completar FPU: arredondamento, FPSCR, NaN/denormal, exceções IEEE-754 e operações fused.
- [ ] Completar VMX128: codificação Xenon, permutações, saturação, comparações, conversões, loads/stores e operações específicas.
- [ ] Implementar exceções precisas, interrupções, decrementer/timebase e sincronização de instruções.
- [ ] Validar reservas/atomicidade e coerência entre threads.
- [ ] Criar vetores de referência independentes e testes diferenciais para cada instrução.
- [ ] Exercitar blocos de instruções extraídos de executáveis reais autorizados, sem confundir decode com boot.

**Aceitação:** tabela de cobertura sem instruções utilizadas pendentes; testes positivos/negativos por opcode; flags e efeitos colaterais verificados; divergências documentadas.

### 2. Loader XEX e inicialização
- [ ] Fechar parsing/validação de cabeçalhos, security info, optional headers e compressão.
- [ ] Implementar imports, exports, ordinais, thunks, relocations e bibliotecas dependentes.
- [ ] Resolver imports somente quando houver handler com ABI e semântica implementadas.
- [ ] Validar endianness, alinhamento, limites, proteção e rollback de memória.
- [ ] Completar carregamento de executáveis com múltiplas seções e dependências.
- [ ] Implementar caminho de inicialização até o entry point e ciclo de vida da sessão.
- [ ] Diagnosticar crashes com endereço, instrução, registradores, módulo/import e stack trace guest.

**Aceitação:** corpus XEX autorizado com hashes; parser e mapper comparados a ferramentas independentes; imports resolvidos ou explicitamente reportados como ausentes; boot real registrado separadamente.

### 3. Discos e Content
- [ ] ISO/XDVDFS: diretórios, arquivos, limites, arquivos fragmentados e casos inválidos.
- [ ] GOD/SVOD: layout, blocos, tabelas e leitura sob demanda.
- [ ] STFS/Content: árvore, hash blocks, assinaturas/metadata aplicáveis, diretórios e pacotes.
- [ ] Montagem virtual consistente e integração com APIs de filesystem guest.
- [ ] Testar imagens truncadas, corrompidas e grandes sem alocações descontroladas.

**Aceitação:** fixtures sintéticas e imagens de teste autorizadas, verificação cruzada de listagem/extração e testes de stress de I/O.

### 4. Kernel, APIs, memória e execução concorrente
- [ ] Expandir catálogo de exports Xbox 360 e implementar handlers com ABI correta.
- [ ] Completar processos, threads, context switches, prioridades, afinidade e sincronização.
- [ ] Completar MMU Xenon, TLB/segmentos, permissões, faults e coerência.
- [ ] Implementar timers, timebase, interrupções e espera/sinalização.
- [ ] Completar filesystem guest, handles, dispositivos e APIs de sistema.
- [ ] Integrar o runtime ao loop de execução real, sem depender apenas de batches artificiais.
- [ ] Testar deadlocks, race conditions, timeouts, reentrância e encerramento/reabertura de sessão.

**Aceitação:** testes de ABI e estado guest, testes concorrentes determinísticos, logs de chamadas não suportadas e execução real progressiva.

### 5. GPU Xenos
- [ ] Completar decodificação e execução de pacotes PM4 relevantes.
- [ ] Implementar registradores, estados de pipeline, draw/dispatch e sincronização.
- [ ] Completar EDRAM, render targets, depth/stencil, MSAA e resolve.
- [ ] Implementar shaders e tradução de instruções/constantes.
- [ ] Completar texturas, formatos, tiling, mipmaps, filtros e sampler state.
- [ ] Implementar iluminação, blending, efeitos e operações de cópia.
- [ ] Integrar backends reais D3D11, D3D12 e Vulkan; não exibir opção como funcional antes da integração.
- [ ] Otimizar alocação, transferência e shaders para Intel UHD.

**Aceitação:** testes de conformidade por pacote/formato, imagens de referência comparadas pixel a pixel ou com tolerância documentada, testes por backend e captura de GPU.

### 6. Áudio e entrada
- [ ] Completar decodificação/mixagem de áudio Xbox 360 e temporização.
- [ ] Implementar vozes, buffers, efeitos, sincronização A/V e recuperação de underrun.
- [ ] Conectar controles Xbox 360/XInput ao contexto guest.
- [ ] Conectar teclado/mouse com mapeamento por jogo.
- [ ] Implementar deadzone, sensibilidade, rumble quando suportado e baixa latência.

**Aceitação:** testes de buffers/formatos e latência, loopback/captura de áudio e validação de entrada dentro de sessão guest.

### 7. Save States
- [ ] Serializar/restaurar CPU completa, incluindo FPU/VMX e exceções pendentes.
- [ ] Serializar RAM, MMU/TLB, permissões e reservas atômicas.
- [ ] Serializar GPU, EDRAM, comandos e recursos dependentes.
- [ ] Serializar áudio, dispositivos, kernel, processos, threads e sincronização.
- [ ] Serializar filesystem, handles, Content montado e estado da sessão.
- [ ] Versionar formato, validar integridade, compatibilidade e rollback de snapshots inválidos.

**Aceitação:** salvar, encerrar, reiniciar e restaurar a mesma sessão; comparar estado determinístico e continuar a execução. Snapshot parcial não é save state completo.

### 8. Interface e biblioteca
- [ ] Completar destinos e ações de todos os menus.
- [ ] Ligar cada configuração ao backend correspondente e persistir por perfil global/jogo.
- [ ] Completar biblioteca, varredura, formatos, capas importadas e metadados.
- [ ] Integrar provedor de capas com validação de URL, limites, cache e falhas seguras.
- [ ] Completar favoritos, compatibilidade por jogo, perfis de desempenho e logs.
- [ ] Completar gerenciador de Save States sem depender de telas não relacionadas.
- [ ] Validar visualmente a interface no Windows e testar teclado/controle.

**Aceitação:** cada comando de menu executa a ação real correspondente; testes de persistência; validação manual documentada no Windows.

### 9. Memória e desempenho em hardware modesto
- [ ] Medir RSS/working set, memória guest, picos e crescimento por sessão.
- [ ] Reduzir cópias e alocações em XEX, RAM guest, GPU, áudio, biblioteca e snapshots.
- [ ] Limitar caches de capas, metadados, shaders e recursos gráficos.
- [ ] Tratar falhas de alocação com rollback seguro e mensagens úteis.
- [ ] Criar testes de pressão, falha artificial de alocação e sessões prolongadas.
- [ ] Medir desempenho e consumo em Intel UHD e máquina com 4 GB.
- [ ] Preservar x64 portátil e não exigir AVX/AVX2.

**Aceitação:** medições antes/depois reproduzíveis, ausência de regressões, teste sob limite de memória e confirmação de que AVX/AVX2 não é requisito.

### 10. Integração, distribuição e compatibilidade
- [ ] CI Windows e Linux em cada alteração relevante.
- [ ] Testes automatizados por subsistema e testes de integração cruzada.
- [ ] Corpus autorizado de XEX, ISO, GOD e STFS.
- [ ] Testes de jogos de Xbox 360 reais, registrados título a título e sem generalizar resultados.
- [ ] Testes de sessão longa, troca de jogos, salvar/carregar e recuperação de falhas.
- [ ] Benchmarks de CPU/GPU/RAM e compatibilidade por versão/região.
- [ ] Validar ZIP portátil final em instalação limpa do Windows x64.

**Aceitação:** artefato portátil instalado e executado em ambiente limpo; relatório de testes; matriz pública de compatibilidade com evidências.

## Bloqueios conhecidos que impedem declarar 100%

- A ISA PowerPC/FPU/VMX128 ainda não possui cobertura completa demonstrada.
- A execução de jogos de Xbox 360 não está comprovada.
- Imports e APIs do kernel permanecem incompletos; metadados cadastrados não equivalem a handlers funcionais.
- GPU Xenos e backends gráficos ainda são parciais.
- Áudio, dispositivos e integração de entrada em jogo precisam de validação real.
- Save States ainda não abrangem todos os subsistemas.
- Diversas configurações de UI ainda não estão ligadas a backends.
- Estabilidade e desempenho em máquina real de 4 GB ainda precisam de medições.
- A CI verde confirma build/testes automatizados no commit testado, não os itens acima.

## Política de promoção

Manter a versão atual até existir um incremento funcional identificado, implementado, coberto por testes e validado pela CI. O progresso global só deve subir quando a evidência justificar o avanço. O PR #1 já foi integrado em 08/12/2026. Não declarar compatibilidade com jogos sem evidência por título.


## Protocolo reforçado de aceitação (obrigatório para os 67 critérios)

Esta seção prevalece sobre qualquer formulação mais permissiva acima. O rigor adicional não altera retroativamente o estado: nenhum critério passa a aceito sem nova evidência.

### Estados permitidos — não confundir
- **Não iniciado:** não há implementação identificável.
- **Parcial:** existe código, mas falta parte da semântica ou do escopo.
- **Implementado, não validado:** código revisado existe, mas não passou por todas as portas abaixo.
- **Build validado:** compilou no ambiente declarado; isso não prova comportamento correto.
- **Teste validado:** testes específicos passaram; isso não prova equivalência completa nem compatibilidade com jogos.
- **Aceito:** todas as portas obrigatórias do critério foram satisfeitas e as evidências estão anexadas.
- **Bloqueado:** depende de subsistema, ferramenta, hardware ou referência ainda indisponível.

É proibido converter um estado em outro por estimativa, número de linhas, commits, quantidade de testes ou sucesso de CI não relacionado.

### Portas cumulativas para qualquer critério
1. **Escopo fechado:** descrever comportamento incluído, exclusões, pré-condições, entradas, saídas e erros esperados. Critério amplo deve ser decomposto em subitens verificáveis; não pode ser marcado inteiro com implementação parcial.
2. **Rastreabilidade:** ligar requisito a arquivos, funções, commit exato e testes nomeados. Cada alegação deve apontar para evidência específica.
3. **Revisão técnica:** revisão do código para limites, overflow, alinhamento, endianness, estados inválidos, concorrência, recursos, erros e segurança. Registrar problemas encontrados e resolução.
4. **Build reproduzível:** build limpo a partir do commit exato, sem artefatos locais preexistentes, nas plataformas declaradas. Registrar compilador, versão, flags, dependências e logs. Build de uma plataforma não valida outra.
5. **Testes positivos e negativos:** cobrir casos normais, limites, entradas malformadas, falhas e regressões. Testes devem verificar resultados e efeitos colaterais, não apenas ausência de crash.
6. **Oráculo independente:** comparar resultados com especificação primária, hardware/documentação confiável, vetor independente ou implementação de referência. Um teste que repete a lógica do próprio código não é oráculo independente.
7. **Robustez:** executar fuzzing/property-based quando aplicável, testes de stress, sanitizadores ou verificações equivalentes; documentar duração, corpus, seed e falhas. Quando não aplicável, justificar tecnicamente.
8. **Reprodutibilidade da evidência:** publicar commit, comandos, ambiente, logs integrais ou artefatos, hashes de entradas e resultados. Captura de tela isolada ou texto sem identificação não basta.
9. **Regressão:** executar a suíte relevante completa e comparar resultados com baseline; qualquer teste ignorado, instável ou falho deve ser explicitado e impede aceitar a área afetada.
10. **Escopo de plataforma:** validar cada plataforma/backend declarado. Não generalizar Windows para Linux, D3D para Vulkan, ou máquina de desenvolvimento para Intel UHD/4 GB.

### Portas adicionais por tipo de requisito
- **CPU/ISA:** validar cada opcode e variante implementada, decodificação, registradores de entrada/saída, flags, exceções, efeitos de memória e casos de overflow/underflow. Exigir vetores independentes e teste diferencial. Uma instrução implementada não autoriza aceitar o grupo ISA inteiro.
- **XEX/formatos:** corpus versionado e autorizado com hashes; arquivos válidos, inválidos, truncados e adversariais; comparação de metadados, seções, imports e mapeamento com pelo menos uma ferramenta independente. Parser aprovado não significa executável inicializado.
- **Kernel/APIs:** cada export precisa de ABI, ordinal/nome, parâmetros, retorno, efeitos colaterais, estado de erro e teste de integração. Stub, retorno constante, export catalogado ou fallback silencioso não conta como implementação funcional.
- **GPU:** validar pacote, estado, shader, formato e operação com referência visual numérica; tolerância e métrica devem ser declaradas antes do teste. Captura de tela sem comparação não aprova conformidade.
- **Áudio/entrada:** validar conteúdo, temporização, latência, sincronização, interrupções e comportamento durante sessão real; dispositivo enumerado não significa integração guest.
- **Save state:** salvar, fechar completamente o processo, reiniciar e restaurar; comparar estado observável de CPU, RAM, GPU, áudio, kernel, threads e dispositivos; repetir em ciclos e rejeitar snapshots incompatíveis/corrompidos. Salvar somente RAM não é save state completo.
- **UI:** cada ação precisa executar o backend real, persistir corretamente e apresentar erro recuperável. Botão, menu ou configuração visual sem efeito funcional não conta.
- **Desempenho:** medir em máquina física identificada, incluindo Celeron/Intel UHD/4 GB quando esse for o alvo; publicar working set/RSS, picos, FPS/frametime quando aplicável, temperatura/limites e duração. Não usar estimativas ou máquinas mais fortes como substituto.
- **Compatibilidade de jogo:** cada título deve ter identificação, região/edição, hash do executável e mídia, configuração, hardware, commit, logs e resultado observado. Distinguir: reconhecido, carregado, entry point alcançado, menu, gameplay, jogável e concluído. Só declarar “jogável” com sessão interativa estável e critérios objetivos publicados. Um título nunca prova compatibilidade de outro.

### Critérios para rejeitar uma aprovação
Reprovar ou devolver para estado parcial se ocorrer qualquer um destes casos:
- teste ausente, não reproduzível, ignorado ou sem assertivas relevantes;
- comparação apenas contra a própria implementação;
- stub, placeholder, caminho não conectado ou opção visual sem efeito;
- sucesso obtido somente com fixture simplificada que não cobre o requisito declarado;
- erro conhecido, crash, corrupção silenciosa, race condition ou regressão no escopo;
- dependência de artefato local não versionado;
- resultado extrapolado de uma arquitetura, backend, plataforma ou jogo para outro;
- ausência de hash/commit/ambiente que permita repetir a validação.

### Regra de aprovação e auditoria
Um critério só recebe [x] quando todas as portas gerais e específicas aplicáveis estiverem satisfeitas. Caso contrário permanece [ ] e recebe estado descritivo (parcial, implementado não validado, build validado, teste validado ou bloqueado) no relatório de evidências. Não usar “quase aceito”, não arredondar frações e não somar estados diferentes como aceitação.

Toda alteração de status deve registrar: ID do critério, evidência, commit, workflow/run e jobs, comandos, ambiente, hashes, resultados, limitações e responsável pela revisão. Evidência expirada ou invalidada por regressão reabre o critério. A auditoria deve ser refeita após mudanças que afetem o comportamento.

**Contagem formal preservada:** 0/67 critérios aceitos. O índice estimado de implementação está separado e é 34,2% nesta auditoria ponderada; jogos de Xbox 360 comprovados continuam em 0. Este protocolo aumenta a exigência de prova e não representa implementação adicional.


## Registro de implementação — controle de disponibilidade da FPU Xenon
- **Commits:** `9b98b81f65150bbc70c85699dbbfadf79ef20256` (controle MSR[FP]) e `e5c6c4507904d7d7a1f92df12e0ba8d56130952a` (regressões).
- **Arquivos:** `include/onix360/cpu/powerpc_interpreter.hpp`; `tests/powerpc_interpreter_tests.cpp`.
- **Código registrado:** instruções FPU nos grupos 48–55, 59 e 63 retornam `FloatingPointUnavailable` quando MSR[FP] (bit 13) está limpo; o caminho de entrega converte o resultado em exceção no vetor `0x800`.
- **Cobertura adicionada:** execução bloqueada sem alteração do destino; entrega de exceção e gravação de SRR0/vetor.
- **Estado:** implementação registrada; validação de build e testes pendente da CI dos commits acima. Não aceita nenhum critério por enquanto.
- **Limites conhecidos:** esta alteração não implementa toda a semântica FPU, FPSCR, exceções precisas, VMX128 ou compatibilidade de jogos. O controle MSR[FP] deve ainda ser conferido contra a documentação Xenon/PowerPC e vetores independentes antes de aceitação.


## Registro de implementação — NtProtectVirtualMemory
- **Commits:** `ba74be9` (proteção transacional de páginas), `642f5ba` (testes da AddressSpace), `37f14e8` (handler do kernel), `404a66b` (ordinal/export), `a1b67c0` (testes de integração).
- **Arquivos:** `include/onix360/memory/address_space.hpp`, `include/onix360/kernel/kernel_runtime.hpp`, `include/onix360/kernel/xbox360_export_metadata.hpp`, `tests/address_space_tests.cpp`, `tests/nt_allocate_virtual_memory_tests.cpp`.
- **Código registrado:** export Xbox `NtProtectVirtualMemory` ordinal `0x00E1`; arredondamento de intervalos para páginas de 4 KiB; mudança atômica de permissões em páginas totalmente mapeadas; retorno da proteção anterior; suporte a PAGE_NOACCESS, READONLY e READWRITE.
- **Restrições deliberadas:** proteção executável e modificadores não modelados são rejeitados; regiões que cruzam alocações ou BATs não são alteradas.
- **Testes adicionados:** proteção read-only, PAGE_NOACCESS, restauração read-write, falha de faixa parcial sem mutação, serviço de kernel e rejeição de proteção executável.
- **Estado:** código gravado; CI da revisão integrada ainda em execução. Não aceitar critério até build/testes passarem e a assinatura/semântica ser confirmada com vetores independentes.
- **Save state — framebuffer:** restauração prepara pixels/front/depth em buffers temporários e publica por `swap`; teste escrito para rejeição de snapshot inválido e preservação do estado ativo. Sem falha de alocador injetada; sem build/teste executado. Não implica atomicidade do restore global.
- **Restore global — KernelRuntime:** validação e cópia do estado de scheduler/sincronização/APCs ocorrem uma vez numa instância temporária; o commit no runtime ativo usa `swap_snapshot_state()` e preserva registries/callbacks/bindings host. Teste integrado de APC global já escrito; sem compilação ou execução confirmada. GPU ainda repete restore e pode alocar, portanto a transação global permanece incompleta.


GPU snapshot publication: staged Xenos state is swapped into the live command processor without allocation, host interrupt callback/context remain attached, and pending IRQ delivery is deferred until XenonCore has installed the restored CPU state. A regression test is written; compile/run status remains unverified.


Physical RAM restore publication: staged RAM bytes, page permissions, and write-generation metadata are now exchanged through a noexcept vector swap while retaining the `PhysicalMemory` object address. XenonCore no longer performs a second live RAM copy after validation. A focused regression test was added; compile/run status is unverified. Concurrent-reader atomic visibility and allocation-failure injection remain unverified.


Global restore rejection coverage: added a malformed staged HTAB snapshot case that also changes a staged RAM byte, then checks that live RAM, CPU register state, and active address-space translation remain unchanged. This is a written regression, not yet compiled/executed. HTAB path remains generic experimental PowerPC OEA, not the Xbox 360-specific translation mechanism.


CPU snapshot round-trip coverage: added a machine-level regression that mutates and restores representative GPR/FPR/VMX state, LR/CTR/XER/CR/MSR, segment registers, FPSCR/VSCR, exception-save/fault registers, pending exception and interrupt latches, reservation state, decrementer, timebase, and exception vector. The implementation copies the complete `XenonThreadState`; this change adds coverage rather than claiming new CPU emulation functionality. The test has not yet been compiled or executed.


Reservation-coherence regression coverage: interpreter tests cover same/different 32-byte granules and failed stores. XenonCore integration now covers native PM4_MEM_WRITE and PM4_EVENT_WRITE_SHD invalidating physical reservation tokens, including a contiguous PM4_MEM_WRITE crossing a 32-byte granule boundary and advancing both touched tokens. End-to-end CPU/GPU tests execute LWARX, perform Xenos PM4_MEM_WRITE or CP SCRATCH0 writeback to the reserved physical word, then verify STWCX. fails without overwriting the GPU's newer value. A separate HTAB case covers translated DMA and an unrelated-granule positive control. These tests are authored but have not been compiled or executed.

Reservation-coherence architecture: `docs/reservation-coherency-design.md` describes physical 32-byte granule identity, compact generation tokens, XenonCore address translation, and device writeback integration. Native PM4_MEM_WRITE, PM4_EVENT_WRITE_SHD, and enabled CP scratch-register writeback use the tracked PhysicalMemory write APIs. PM4_MEM_WRITE now rejects multi-DWORD packets when only a scalar write callback is installed; the scalar compatibility path is limited to one DWORD, while XenonCore supplies the tracked atomic range callback. A new three-page range-write regression makes the final page read-only and checks that rejection leaves every byte, the write counter, and reservation tokens unchanged; this is authored coverage, not yet compiled or executed.

Physical reservation tracking: `PhysicalMemory` uses a 16-bit generation per 32-byte granule plus a 64-bit epoch per 4-KiB page (approximately 6.45% metadata overhead). Successful byte writes, scalar/range big-endian writes, and privileged backing writes advance every touched granule; failed and empty writes do not. Snapshot restore/publication invalidates prior tokens. The PowerPC interpreter captures and checks translated physical tokens for LWARX/LDARX and STWCX./STDCX. Wraparound, snapshot, CPU-store, PM4 DMA, CP scratch-register writeback, and cross-granule DMA regressions are present in source. Code/tests are committed; compile/test execution remains unverified.

GPU command-buffer staging: XenonCore now uses one big-endian `PhysicalMemory::read_u32_be` range read for untranslated submissions, so bounds and every page permission are validated before the PM4 image is staged. MMU/HTAB submissions retain per-DWORD virtual reads because the bus does not yet expose a whole-range translation contract. Added an integration regression that places a command image across a physical page boundary, denies reads on the second page, and checks that no partial PM4 command changes the framebuffer. Source changes are committed; compile/test execution remains unverified.


Indexed Xenos draw DMA: added a regression that allows the first 32-bit index DWORD read and faults on the second. It verifies that the failed submission does not increment the draw counter or replace the previously committed `last_draw` indices. The command processor stages indices/topology in its scratch submission and swaps it into the active draw only after validation; this test locks in that failure-atomic publication contract. Test source is committed but has not been compiled or executed in this environment.


Xenos draw framebuffer transaction: the command processor now copies the active color/depth/front-buffer state into reusable staging storage, rasterizes triangles/lines/points there, and publishes the completed frame by noexcept state swap only after the entire draw succeeds. A framebuffer-level regression verifies staging isolation and publication swap; it does not yet simulate a late GPU fragment fault end-to-end. Scratch framebuffer memory is included in GPU memory accounting. Source and test are committed; compile/build/test execution remains unverified.


Late fragment-failure regression: the framebuffer test now injects a fragment callback that succeeds for the first covered pixel and fails on the second. It verifies that the staging target contains a partial write while the live framebuffer remains unchanged, matching the command processor's discard-on-failure publication flow. This is a framebuffer-level failure-injection test, not yet a complete PM4-to-render integration test; source is committed and has not been compiled or executed.

PM4-to-render rollback integration: the indexed native DRAW_INDX_2 test now installs a deliberately invalid fragment control-flow target, submits a draw through the command processor, and checks that failed fragment execution preserves active pixels, the presented front buffer, and present count. This covers the command-processor transaction boundary through PM4 submission; the separate framebuffer callback test still covers a failure after one fragment has already written to staging. Both are authored source tests only; compile/build/CI execution remains unverified.
PM4 fragment rollback test refinement: the integrated failure regression also snapshots the submitted-draw counter and requires it to advance exactly once. This proves the PM4 draw was accepted and dispatched into the render path before fragment shading rejected it; framebuffer pixels, front buffer, and presentation count must remain unchanged. The test executable is registered with CTest as `xenos_command_processor_tests`. Source is committed; no build or test run has been observed yet. The regression now also asserts that the framebuffer already contains nonzero output from an earlier successful indexed draw before injecting the shader fault, preventing a vacuous unchanged-empty-buffer pass. This remains source-only coverage; compilation and execution are unverified. A framebuffer-level multi-primitive regression also completes a first triangle in staging, then injects a fragment failure during a second triangle; it checks that the completed first triangle and partial second-triangle writes remain isolated from the live framebuffer. This does not yet prove the PM4 command processor's full multi-triangle draw path under a late shader fault.


Indexed Xenon floating-point exception delivery: added a focused STFIWX regression that executes with MSR[FP] clear through the architectural exception wrapper. It checks delivery to vector 0x800, preservation of SRR0 at the faulting instruction, and no guest-memory write. Existing indexed FP tests separately cover successful transfers with MSR[FP] enabled and unavailable traps for STFDX/LFDX/LFDUX. The new test source is committed but has not been compiled or executed; exception-delivery correctness remains unverified until CI or a local test run.

Indexed Xenon FPU-unavailable coverage expanded: STFDX, LFDX, and LFDUX now each have source regressions through the architectural exception-delivery wrapper with MSR[FP] clear. Each case checks vector 0x800, SRR0 at the faulting instruction, and preservation of the destination FPR, update-form base register, and guest memory. Together with the STFIWX case, this covers indexed floating-point loads/stores at the exception boundary. Tests are committed as source only; no compilation or execution evidence is available yet.
Indexed Xenon FP memory-exception delivery: added source regressions for unaligned STFIWX and out-of-range STFDX, LFDX, and LFDUX accesses through the architectural exception wrapper. The tests assert AlignmentFault delivery to vector 0x600 and MemoryFault delivery to vector 0x300, preserve SRR0 at the faulting instruction, and verify no partial store, destination-FPR update, or update-form RA change. These are committed source tests only; they have not been compiled or executed, so delivery and rollback behavior remain unverified pending CI.
Indexed-independent Xenon integer memory exception preservation: extended the architectural exception-delivery test target with out-of-range STW and STWU plus unaligned LHZ. Assertions cover vectors 0x300/0x600, faulting SRR0, DAR, unchanged load destination, unchanged update-form RA, and unchanged guest RAM after a failed store. These are source-level regressions only; compilation and execution have not been verified.

Virtual cross-page permission regression: `powerpc_exception_delivery_tests` now requests a four-byte access spanning the final two bytes of a writable virtual page and the first two bytes of a read-only page. The translation must reject the write because the second page denies write access; the test then reads back the physical bytes on the first page to ensure they were not modified. A companion read translation confirms the same adjacent mappings remain readable. This directly tests `AddressSpace::translate_range` preflight behavior, not a guest instruction that straddles a page boundary (the current integer instruction alignment rules prevent that particular case). Source is committed; compilation and execution remain unverified.

Software-page memory-bus scatter/gather: `AddressSpaceMemoryBus::read_guest` and `write_guest` now split non-HTAB accesses at virtual page boundaries instead of requiring the complete range to map to one contiguous physical host span. Both paths preflight each virtual-page chunk; reads stage their output before publishing it to the caller, and writes validate all chunks before the first physical write. Added a bus-level regression mapping adjacent virtual pages to noncontiguous physical frames and checking cross-page write placement plus readback. This does not establish atomicity against concurrent remapping or physical-memory mutation between preflight and transfer. Source and regression are committed; compilation and execution remain unverified.

Software-page scatter/gather write rejection: added a negative bus-level regression with adjacent virtual pages mapped to noncontiguous physical frames, where the first page is writable and the second is read-only. A four-byte write straddling the boundary must be rejected during translation preflight, and the test reads back the first frame to assert its seeded bytes are unchanged. This verifies no partial write for a later-page permission failure in the non-HTAB bus path; it does not establish concurrency atomicity or guest-instruction integration. Source is committed but compilation and execution remain unverified.

Guest-instruction integration for cross-page permission failure: `powerpc_exception_delivery_tests` now executes an actual STSWI byte-string store through `execute_with_exception_delivery` and `AddressSpaceMemoryBus`. The eight-byte transfer begins four bytes before a virtual-page boundary; the first mapping is writable and the second is read-only and physically noncontiguous. Assertions require a data-storage exception (vector 0x300), SRR0 at the STSWI instruction, DAR equal to the original effective address, source GPR preservation, and unchanged bytes in the first physical frame. This connects the bus preflight guarantee to the interpreter's architectural exception path. Source is committed; build and execution remain unverified.

Guest-instruction integration for cross-page scatter/gather reads: `powerpc_exception_delivery_tests` now executes LSWI through `execute_with_exception_delivery` and `AddressSpaceMemoryBus`. The success case reads eight bytes split across two noncontiguous physical frames and checks the two destination GPRs and PC advance. The fault case makes the second page non-readable and checks data-storage exception delivery (vector 0x300), SRR0/DAR, and preservation of both destination GPRs. Source is committed; compilation and execution remain unverified.

Maximum-length LSWI and register wraparound: added an instruction-level regression for `NB=0` (32-byte transfer), starting at destination `r30`. It verifies big-endian packing into `r30`, `r31`, then `r0` through `r5`, plus normal PC advancement and no pending exception. This complements the cross-page gather success/fault tests. Source is committed; compilation and execution remain unverified.

Maximum-length STSWI and store-fault isolation: added instruction-level coverage for `NB=0` (32-byte transfer) starting at source `r30`, verifying big-endian packing through `r31` and wrap to `r0`–`r5`. A second case begins 16 bytes before a virtual-page boundary, with the first physical frame writable and the next read-only; it requires data-storage exception delivery and confirms the first 16 physical bytes remain unchanged. Source is committed; compilation and execution remain unverified.

Indexed integer word/halfword operations: `powerpc_exception_delivery_tests` now exercises LWZX, LHZX, STWX and STHX through `AddressSpaceMemoryBus`, checking RA+RB effective-address calculation and big-endian data transfer. Negative cases verify that an unmapped LWZX preserves its destination and records the effective address in DAR, an unmapped STWX leaves its source register intact, and an unaligned LHZX raises the alignment vector while preserving its destination. Source is committed; compilation and execution remain unverified.

Indexed update-form integer memory operations: source regressions now cover LWZUX, LBZUX, LHZUX, STWUX, STBUX and STHUX. Successful cases verify the computed RA+RB address, load extension/data or stored big-endian bytes, and RA update only after the transfer. A faulting STWUX case checks that the base and source registers remain unchanged while DAR records the failing effective address. These are committed source tests; no build or test execution is claimed.

Indexed update-form operand validation: `powerpc_interpreter_tests` now checks that LWZUX and STWUX reject RA=0, and LHZUX rejects RT=RA, without changing registers, memory, or PC. A positive STHUX case checks that a distinct source register is stored before RA is updated. `powerpc_exception_delivery_tests` additionally checks that a faulting LWZUX preserves both RA and RT. These are source-level regressions only; compilation, execution, and CI remain unverified.


Hashed-page-table permission integration: added source-level coverage in `powerpc_exception_delivery_tests` for the Xenon memory bus using a guest HTAB mapping. The regression checks supervisor-key and problem-key reads under PP=3, rejects stores for both keys without changing the mapped physical bytes, verifies a successful read sets PTE1.R without setting PTE1.C, and confirms the segment no-execute bit blocks instruction fetch. This exercises the HTAB walker together with segment-register key selection and PP access checks; it does not yet establish full TLB behavior, concurrent page-table mutation safety, or hardware-reference equivalence. The test has been committed but has not been compiled or executed.

Targeted software-TLB maintenance: `AddressSpace` now exposes per-effective-page translation-cache invalidation and cache-only full invalidation, separate from guest mapping removal (`flush()`). The address-space regression warms a translation, invalidates only its page, checks a fresh lookup and repopulation, then flushes only the cache and verifies the guest mapping remains available. This is a host software-cache primitive; it is not yet execution of Xenon `tlbie`, `tlbia`, or `tlbsync`, nor a model of hardware TLB broadcast/coherency. Source and tests are committed but have not been compiled or executed.


## Regressões adicionais — LMW/STMW (24/12/2026)

- `tests/powerpc_interpreter_tests.cpp` cobre os casos de janela GPR 28–31 em ordem big-endian e o limite `RT/RS=31`, que transfere somente GPR31.
- `tests/powerpc_exception_delivery_tests.cpp` verifica falha de LMW com memória insuficiente: vetor de data-storage (`0x300`), `SRR0` e `DAR` preservados, sem publicar parcialmente os registradores de destino.
- O mesmo teste verifica STMW fora dos limites: exceção de data-storage e nenhuma alteração no prefixo acessível da RAM.
- A implementação existente de LMW já lê a janela completa para um buffer temporário antes de atualizar GPRs; STMW monta o bloco completo e delega uma escrita de intervalo único. Esta rodada adiciona regressões de falha para essas garantias, sem alegar mudança na semântica do interpretador.
- **Evidência:** testes-fonte adicionados; ainda não compilados nem executados nesta branch. Nenhum resultado de CI foi inferido.

PowerPC TLB maintenance instruction integration: the interpreter now recognizes privileged `tlbie`, `tlbia`, and `tlbsync`. `tlbie` passes the effective address from RB to the active memory-bus page invalidator; `tlbia` requests a cache-only flush; `tlbsync` issues a sequentially consistent host fence for the current single-core model. Problem-state execution raises a program exception, and cache-maintenance instructions requiring a bus reject execution when the relevant callback is absent. Source regressions cover callback dispatch, RB address selection, full flush, synchronization execution, privilege rejection, and missing-bus behavior. This currently invalidates the software AddressSpace translation cache only; the hashed-page-table path has no separate cached TLB yet, and multiprocessor shootdown/hardware timing are not modeled. Changes are committed but have not been compiled or executed.


## LMW/STMW e MMU — travessia de páginas (24/12/2026)

- Regressão integrada com `AddressSpaceMemoryBus`: LMW (`r30–r31`) lê dois words que atravessam páginas virtuais mapeadas para frames físicos não contíguos.
- STMW (`r30–r31`) grava os dois words em frames físicos distintos e verifica os bytes big-endian.
- Falha de leitura na segunda página do LMW: exige exceção de data-storage, `SRR0` / `DAR` corretos e preservação de ambos os GPRs de destino.
- Falha de permissão na segunda página do STMW: exige exceção, preservação dos GPRs fonte e nenhuma alteração no prefixo físico da primeira página.
- Estes testes exercitam instruções guest reais através do callback de memória/MMU software-page; não representam validação da HTAB hashed translation nem prova de execução de jogo.
- **Evidência:** código de teste adicionado; compilação, execução e CI continuam pendentes.

Standalone hashed-page-table bus correction: `AddressSpaceMemoryBus::translate` no longer requires an auxiliary `AddressSpace` when a configured PowerPC hashed page table and physical memory are present. The regression constructs an HTAB-backed bus with a null `AddressSpace`, verifies the effective-to-physical translation, and reads guest bytes through its callbacks. This closes an integration dependency in the HTAB path; it does not add an HTAB translation cache or change TLB invalidation semantics. Source changes are committed but have not been compiled or executed.

Hashed translation TLB: `AddressSpaceMemoryBus` now maintains a fixed 64-entry, round-robin software cache for successful 4 KiB HTAB translations, keyed by VSID and effective page. Each access still rechecks segment direct-store/no-execute state, problem/supervisor key, PP permission, physical-memory permission, and updates the PTE R/C bits. `tlbie` invalidates the current segment's VSID/effective-page entry; `tlbia` flushes the bus cache as well as the AddressSpace cache. Regression source checks repeated-page cache hits, correct page-offset reconstruction, selective invalidation, and full flush by observing HTAB walk counters. This is a functional software model, not a cycle-accurate hardware TLB or multiprocessor shootdown. Tests have not been compiled or executed.


## LMW/STMW pela HTAB hashed — travessia e falha de permissão (24/12/2026)

- Regressão integrada com `AddressSpaceMemoryBus` usando `PowerPcHashedPageTable` como tradutor ativo e sem depender de `AddressSpace`.
- Duas páginas efetivas adjacentes são mapeadas para frames físicos não contíguos; LMW carrega GPR30–GPR31 em big-endian atravessando a fronteira.
- STMW grava os dois words nos frames distintos e verifica os bytes resultantes.
- Caso negativo: a primeira PTE permite escrita e a segunda usa PP=3; a falha na segunda página deve entregar data-storage (`0x300`), registrar `SRR0`/`DAR`, preservar os GPRs fonte e não modificar o prefixo físico da primeira página.
- A cobertura exercita o walker HTAB, as verificações PP e o caminho de pré-validação por página. Não comprova equivalência completa com o hardware Xenon, comportamento sob remapeamento concorrente, nem execução de jogos.
- **Evidência:** teste-fonte adicionado no commit `3d92fef`; ainda não compilado nem executado. Nenhum resultado de CI foi inferido.

HTAB PTE coherence: `PowerPcHashedPageTable::overlaps_storage` detects writes intersecting the configured physical HTAB range. Successful guest stores through `AddressSpaceMemoryBus::write_guest` selectively invalidate cache entries whose PTE bytes overlap the written physical chunks. The per-physical-page mapping generation independently rejects all other cached entries backed by the same metadata page, while translations backed by different PTE pages remain eligible for cache hits. Regression source maps the physical page containing a PTE into guest space, edits PTE1 through the guest write callback, verifies the next translation observes the new RPN, then restores the original mapping and verifies it again. This catches writes performed through this bus; host-side direct writes to `PhysicalMemory` or other writers must explicitly invalidate/flush the bus cache. In addition, `PowerPcHashedPageTable` now exposes a configuration-generation counter; every successful `configure` and unconfigured snapshot restore advances it, and each cached translation records the generation it came from. A direct HTAB reconfiguration therefore makes old cache entries unusable on their next lookup, even if it bypasses the SDR1 helper. R/C-bit updates do not advance the HTAB configuration generation because they do not change mapping semantics. To cover writers outside the guest bus, `PhysicalMemory` now exposes a separate coarse `mapping_generation`: ordinary byte/DWORD writes, privileged backing writes, snapshot restores and RAM snapshot publication advance it; the dedicated HTAB metadata DWORD write advances ordinary write/reservation tracking but deliberately leaves mapping generation unchanged. Each hashed TLB entry records both the HTAB configuration generation and physical mapping generation, so direct host/device PTE writes and other physical mutations make old entries unusable. This is deliberately conservative and global to the RAM object: unrelated physical writes can also make an entry stale on next lookup; page-scoped generations may optimize this later. Regression source checks direct `configure`, host-side PTE remap/restore, and that R/C updates do not advance mapping generation. Test source is committed but not compiled or executed.


Additional HTAB fault regression: LMW now has a source test where the first effective page is mapped and readable but the second-page PTE is absent. The test requires a data-storage exception, the original faulting PC and effective address in SRR0/DAR, and preservation of the entire destination GPR window even though the first physical word is accessible. This exercises the hashed walker’s missing-PTE path and the existing staged LMW register publication. Test source is committed but has not been compiled or executed.


## Regressões HTAB — preservação dos bits R/C em falha (24/12/2026)

- `AddressSpaceMemoryBus::translate` agora permite validar traduções HTAB sem atualizar os bits R/C; a pré-validação de todos os segmentos de uma operação multic página usa esse modo sem efeitos colaterais.
- Após a pré-validação, a transferência efetiva continua marcando R nas leituras e R/C nas escritas por meio das traduções usadas para acessar cada página.
- `tests/powerpc_exception_delivery_tests.cpp` adiciona regressões de LMW e STMW que atravessam páginas físicas não contíguas e falham por permissão na segunda página. Além de verificar exceção, DAR/SRR0 e preservação de GPRs/memória, os testes conferem que o primeiro PTE não recebeu R/C apenas por ter sido inspecionado na pré-validação.
- A proteção de leitura é exercitada com a chave de supervisor ativa e PP=0 na segunda PTE; a proteção de escrita usa PTE com PP=3.
- **Limites:** os testes são código-fonte ainda não compilado nem executado nesta branch. A alteração não prova atomicidade contra remapeamento concorrente ou falhas físicas inesperadas durante a fase de transferência; o modelo continua sem coerência multiprocessador/ciclo-a-ciclo.


## HTAB — confirmação de R/C em sucesso e falha da escrita de PTE1 (24/12/2026)

- `tests/powerpc_exception_delivery_tests.cpp` verifica acessos multic página bem-sucedidos: LMW define R nas duas PTEs sem definir C; STMW define R e C nas duas PTEs.
- `tests/powerpc_hashed_page_table_tests.cpp` força uma falha na atualização de PTE1: a página física que contém o HTAB permanece legível, mas não gravável. `mark_access` deve retornar `PermissionDenied` e manter PTE1, R e C inalterados.
- Esses casos complementam os testes anteriores de falha de pré-validação: agora há cobertura-fonte para bits R/C em sucesso, proteção posterior na operação multic página e falha no próprio write de PTE1.
- **Evidência:** alterações de teste ainda não compiladas nem executadas nesta branch; nenhum resultado de CI é declarado.


## Coerência do cache HTAB após remapeamento de PTE (24/12/2026)

- O cache de traduções HTAB compara a geração de configuração da tabela e a geração de mapeamento da memória física. Escritas normais e escritas privilegiadas rastreadas que podem alterar PTEs avançam a geração de mapeamento; atualizações internas R/C usam o caminho de metadados e não invalidam traduções.
- `PowerPcHashedPageTable::mark_access` agora evita reescrever PTE1 quando os bits R/C solicitados já estão definidos, preservando o comportamento de cache sem writes redundantes.
- `tests/powerpc_interpreter_tests.cpp` aquece uma tradução, verifica que uma atualização apenas de R/C não força nova caminhada HTAB e, em seguida, modifica PTE1 para apontar para outro frame físico. A leitura seguinte deve observar os bytes do novo frame e provocar uma nova caminhada.
- **Limites:** regressões adicionadas ao código-fonte, ainda sem compilação/execução ou resultado de CI confirmado. A geração é global à RAM: uma escrita comum pode invalidar mais traduções que o estritamente necessário. Isso prioriza correção sobre granularidade de desempenho; não representa TLB multicore ou coerência de hardware ciclo-a-ciclo.


## Instruções de manutenção TLB com cache HTAB real (24/12/2026)

- `tests/powerpc_interpreter_tests.cpp` exercita `tlbie` usando o callback real do `AddressSpaceMemoryBus`: duas páginas ficam no cache; a instrução invalida somente a página efetiva selecionada por RB e mantém a outra válida.
- O teste confirma que a tradução invalidada pode ser preenchida novamente.
- `tlbia` é testada contra o mesmo cache real e deve invalidar todas as entradas válidas; uma tradução pode ser preenchida novamente depois do flush.
- `tlbsync` executa a barreira de ordenação e não deve descartar uma tradução válida.
- **Limites:** testes adicionados ao código-fonte, ainda não compilados nem executados. A cobertura valida o modelo de cache software e o despacho das instruções; não prova temporização, broadcast entre núcleos, nem todas as variantes arquiteturais de TLB do Xenon.


## HTAB — invalidação seletiva por página física (24/12/2026)

- `PhysicalMemory` mantém agora uma geração de mapeamento para cada página física de 4 KiB, além do contador global de diagnóstico.
- Escritas normais, escritas privilegiadas rastreadas e publicação/restauração de snapshots avançam as gerações das páginas físicas afetadas; operações que atravessam uma fronteira avançam todas as páginas tocadas.
- Atualizações de metadados R/C dos PTEs continuam sem avançar a geração de mapeamento da página, pois não alteram a tradução.
- Cada entrada do TLB HTAB guarda a geração da página física que contém o PTE correspondente. O cache valida essa geração e a geração de configuração da HTAB antes de reutilizar a tradução.
- Regressão-fonte adicionada: depois de aquecer uma tradução, uma escrita em uma página física sem relação com o PTE não deve provocar nova caminhada HTAB. Os testes existentes de remapeamento direto/por guest continuam cobrindo alterações na página que contém o PTE.
- **Limites:** o contador por página é conservador dentro da própria página de 4 KiB; qualquer escrita normal nessa página invalida a entrada, mesmo se atingir bytes não relacionados ao PTE. As alterações ainda não foram compiladas nem executadas; nenhum resultado de CI ou execução de jogo é declarado.


## Troca de VSID via MTSR/MTSRIN com cache HTAB aquecido (24/12/2026)

- `tests/powerpc_interpreter_tests.cpp` cria duas PTEs para o mesmo endereço efetivo sob VSIDs distintos, apontando para frames físicos diferentes e com conteúdos-sentinela distintos.
- Com a tradução do VSID original já aquecida, `MTSR` troca SR0 para o VSID alternativo; uma leitura pelo mesmo endereço efetivo deve retornar o conteúdo do segundo frame.
- O teste verifica que as duas entradas coexistem no cache, restaura o VSID original e confirma que sua tradução remapeada continua correta.
- O mesmo ciclo é repetido usando `MTSRIN`, com RB selecionando SR0.
- **Limites:** regressão de integração adicionada ao código-fonte, ainda não compilada nem executada. Isso verifica a separação de cache por VSID e a seleção dos registradores de segmento no modelo atual; não valida todos os formatos de SR, os efeitos completos de proteção/chaves, ou coerência multicore.


- Ajuste da regressão: a tradução original é aquecida novamente depois da inserção da PTE alternativa, para que ambas as entradas comparem a mesma geração de metadados HTAB. Os bytes esperados ao restaurar o VSID original são os do frame original, antes do teste separado de remapeamento PTE.


## Gerações físicas por página — regressões adicionais (24/12/2026)

- A cobertura HTAB agora inclui uma escrita física de dois bytes que atravessa o limite entre duas páginas de 4 KiB; ambas as gerações devem avançar exatamente uma vez.
- Foi acrescentada uma regressão de restauração de snapshot: a geração da página física consultada deve avançar após a publicação dos bytes restaurados, invalidando traduções que poderiam depender de PTEs nessa página.
- A regressão anterior continua verificando que uma escrita em página física não relacionada preserva a tradução HTAB aquecida.
- **Limites:** estes casos estão apenas no código-fonte. Ainda não houve compilação nem execução, e a publicação via swap_snapshot_state ainda precisa de uma regressão específica de cache HTAB para fechar a cobertura do caminho usado por restauração transacional.


## Exceções de instruções convidadas para permissões Ks/Kp do segmento (24/12/2026)

- `tests/powerpc_exception_delivery_tests.cpp` acrescenta integração do HTAB com instruções guest `STW` e `LWZ`.
- Em supervisor, SR.Ks=1 com PTE PP=01 rejeita `STW`; o teste exige exceção Data Storage (vetor 0x300), SRR0 no PC da instrução, DAR no endereço efetivo e preservação do registrador fonte e da memória.
- Em problem state, MSR[PR]=1 seleciona Kp, não Ks. Com Kp=0 e PP=01, o mesmo `STW` é permitido e os bytes físicos são verificados.
- Com Kp=1 e PP=00, `LWZ` é rejeitado; o teste verifica vetor, SRR0, DAR e preservação do GPR destino.
- **Limites:** testes adicionados ao código-fonte; não compilados nem executados nesta etapa. A matriz de PP para Ks/Kp e a proibição de fetch por SR.N já têm testes separados no `powerpc_interpreter_tests`; esta adição cobre entrega de exceção por instrução guest para as permissões de dados.


## HTAB — publicação transacional de RAM (24/12/2026)

- Adicionada regressão no caminho de `swap_snapshot_state`: prepara uma imagem física em staging a partir do snapshot atual, publica-a na RAM viva e verifica que a geração da página que contém a HTAB avança.
- A regressão aquece o cache antes da publicação e exige uma nova caminhada HTAB após a troca, preservando o endereço físico esperado. Isso verifica a coerência do cache quando o objeto `PhysicalMemory` mantém seu endereço, mas seu conteúdo é substituído.
- **Limite:** teste de fonte ainda não compilado/executado. A regressão cobre publicação de conteúdo equivalente; não substitui ainda um teste de publicação de uma tabela PTE efetivamente remapeada.

- Complemento: a regressão agora também prepara uma imagem em staging com PTE1 alterado (PA `0x2000` → `0x3000`), publica-a e exige que a tradução observe `0x3000` após nova caminhada; uma segunda publicação restaura a imagem original e exige `0x2000`. Isso cobre mudança efetiva de mapeamento através de `swap_snapshot_state`, não apenas publicação equivalente.
- Continua sendo cobertura de código-fonte: ainda não há compilação nem execução confirmada.


Instruction-storage exception integration: `powerpc_exception_delivery_tests` now drives `fetch_and_execute_with_exception_delivery` against an executable virtual page while the selected segment has N=1. The regression expects a fetch failure to enter vector `0x400` and save the faulting PC in `SRR0`; a second run with N cleared must fetch and execute the mapped instruction and advance PC. This covers the guest fetch-to-exception path, not merely the low-level fetch callback. The source test has been committed but has not been compiled or executed.


## HTAB — gerações por página e metadados R/C (24/12/2026)

- Regressão adicional verifica que `mark_access` pode definir o bit C (changed) por meio da escrita de metadados sem incrementar a geração global nem a geração da página física que contém a PTE.
- Em seguida, a tradução da mesma página deve continuar usando a entrada de software TLB aquecida, sem uma nova caminhada HTAB. A chamada explícita de `lookup` usada para obter a PTE é contabilizada separadamente no contador esperado.
- **Limite:** teste adicionado ao código-fonte, ainda sem compilação/execução confirmada.


## HTAB — revalidação de permissões com tradução em cache (24/12/2026)

- Regressão aquece o software TLB e, sem invalidá-lo, altera `MSR[PR]` e a chave de segmento `Kp`. A leitura sob chave de problema permanece permitida para PP=3, enquanto a escrita é negada; o contador de caminhadas HTAB deve permanecer inalterado.
- Outra verificação ativa o bit segmentar no-execute e exige `PermissionDenied` para fetch; ao limpar o bit, o fetch volta a ser permitido usando a mesma tradução em cache.
- Isso valida que o cache armazena a tradução, não uma decisão de autorização: privilégios, chaves e no-execute são reavaliados a cada acesso.
- **Limite:** regressões adicionadas ao código-fonte; não compiladas nem executadas nesta etapa.


Instruction-storage handler round-trip: `powerpc_exception_delivery_tests` now runs a mapped guest handler through the real fetch/execute boundary. A segment-N fetch fault enters vector `0x400` and saves `SRR0`/`SRR1`; the handler executes privileged `MTSR` to clear N for the faulting segment, then executes `RFI`. The test checks that `RFI` restores the interrupted PC and MSR, preserves the handler's updated segment register (segment registers are not implicitly restored by RFI), clears the pending exception, and allows the original guest instruction to execute. Source-only regression; not compiled or run.


Nested synchronous exception semantics: `powerpc_exception_delivery_tests` now starts with an active instruction-storage exception handler and triggers a synchronous system-call exception from that handler. It verifies that the architectural single `SRR0`/`SRR1` pair is overwritten with the nested handler context (`SRR0` after the SC instruction, `SRR1` containing the handler MSR), and that `RFI` returns to the handler continuation. This is not a hardware-managed nested exception stack: software handlers must save the prior SRR pair themselves before enabling or invoking nested exception paths. Source test only; not compiled or executed.


## Xenon — entrega de exceções em falhas HTAB com TLB aquecido (24/12/2026)

- Adicionado teste de store em modo problema com tradução HTAB previamente armazenada: PP=3 nega a escrita, a entrega deve produzir exceção de armazenamento de dados no vetor `0x300`, preservar `SRR0` como PC da instrução, registrar `DAR` com o endereço efetivo e preservar o GPR de origem.
- Adicionado teste de busca de instrução com tradução HTAB e bit segmentar no-execute: a falha deve produzir exceção de armazenamento de instrução no vetor `0x400`, com `SRR0` igual ao endereço de busca.
- Os testes cobrem a passagem da falha de permissão pelo wrapper de entrega de exceções, além dos testes anteriores de tradução e autorização.
- **Limite:** código de teste apenas; não compilado nem executado. O teste de fetch usa o endereço mapeado e verifica a falha antes de decodificar a instrução.

Software-stacked nested exception regression: `powerpc_exception_delivery_tests` now exercises the handler's supported `mfspr`/`mtspr` paths to save `SRR0`, `SRR1`, and `DAR` into GPRs before a nested `SC`; after the nested exception overwrites the hardware save registers, the handler restores all three SPRs and executes `RFI`. The assertions cover the original guest PC/MSR restoration and preserved DAR. This is a source-level regression only; compilation and execution have not been performed.

Guest-memory exception-frame regression: `powerpc_exception_delivery_tests` now saves `SRR0`, `SRR1`, and `DAR` using `MFSPR` plus guest `STW` instructions into a 12-byte big-endian exception frame; triggers a nested `SC`; reloads the frame using guest `LWZ`; restores the SPRs using `MTSPR`; and executes `RFI` to resume the original guest context. The test checks the exact stored byte order and restored register values. Source-only coverage: it has not been compiled or executed, and does not establish a complete OS ABI or stack-frame convention.


## Xenon — escrita HTAB atravessando páginas (24/12/2026)

- Novo teste de integração executa `STMW` alinhado no deslocamento `0xFFC`: o primeiro registrador seria gravado na última palavra da primeira página e o segundo na página HTAB seguinte. A primeira página tem PP=3 e a segunda PP=1 (somente leitura).
- A entrega esperada é uma exceção de armazenamento de dados (`0x300`), com `SRR0` no PC da instrução e `DAR` no endereço efetivo inicial. O GPR de origem deve permanecer intacto.
- O teste também confere que a última palavra da primeira página não foi alterada: validação integral do intervalo deve preceder qualquer escrita parcial.
- **Limite:** teste adicionado ao código-fonte, ainda sem compilação ou execução confirmada. A cobertura não substitui validação de hardware nem teste de jogo comercial.

Faulted software exception-frame save: `powerpc_exception_delivery_tests` now uses an intentionally truncated 8-byte guest buffer for a three-word frame. Two `STW` instructions successfully store `SRR0` and `SRR1`; the third store of `DAR` faults at effective address 8. Assertions check Data Storage exception delivery, `SRR0` at the faulting handler instruction, `DAR=8`, unchanged source GPR, and the exact big-endian bytes of the successfully written prefix. This documents that sequential handler stores are not an atomic frame transaction: a handler must validate/probe its stack range or provide recovery before relying on a complete frame. Source-only; not compiled or executed.


## Xenon — LMW HTAB com falha na segunda página (24/12/2026)

- Novo teste de integração executa `LMW` a partir da última palavra de uma página HTAB PP=3 para uma segunda página PP=0, com chave de problema habilitada. A primeira palavra é legível; a segunda página nega leitura.
- A operação deve entregar exceção de armazenamento de dados (`0x300`), registrar o PC da instrução em `SRR0` e o endereço efetivo inicial em `DAR`, sem alterar nenhum dos GPRs de destino.
- O cenário complementa o teste `STMW` anterior: valida a preservação de destinos em leitura multi-palavra quando a autorização da faixa falha em uma página posterior.
- **Limite:** teste-fonte adicionado, sem compilação ou execução confirmada; não constitui validação de compatibilidade com jogos.

Exception-frame full-range preflight: `powerpc_exception_delivery_tests` adds a page-by-page software preflight for a 12-byte exception frame before issuing any guest `STW` instructions. The negative case maps the second virtual page read-only and confirms the first physical page remains unchanged because no stores are issued. The positive case remaps the second page writable at a non-contiguous physical frame, validates the whole range, then executes three guest `STW` instructions through `AddressSpaceMemoryBus` and checks the big-endian frame bytes across both physical frames. This demonstrates a software-handler pattern, not a new architectural instruction or atomic multi-store primitive. Source-only; not compiled or executed.


## Xenon — DSISR básico e SPR 18 (24/12/2026)

- `XenonThreadState` agora mantém DSISR de 32 bits e o reinicia no reset da CPU.
- A entrada pela exceção Data Storage (`0x300`) limpa DSISR para falhas de leitura e define `0x02000000` (DSISR store-indication) para instruções de armazenamento D-form atualmente reconhecidas pelo wrapper: `STW`, `STWU`, `STB`, `STBU`, `STH`, `STHU` e `STMW`.
- `MFSPR`/`MTSPR` agora leem e escrevem DSISR no SPR 18, com acesso privilegiado, seguindo o tratamento de DAR/SRR0/SRR1 já existente.
- Testes-fonte adicionados: DSISR de leitura versus escrita em exceções e leitura/escrita privilegiada do SPR 18.
- **Limitações importantes:** ainda não são derivados os bits de causa de proteção/tradução (`PROTFAULT`, `NOHPTE`, etc.) porque o callback de memória atual reduz os erros a sucesso/falha booleana e não expõe a causa. Instruções de armazenamento indexadas do grupo XO 31 ainda não são classificadas pelo wrapper. Não foi compilado nem executado.

HTAB-backed exception-frame preflight: `powerpc_exception_delivery_tests` now repeats the 12-byte software exception-frame preflight using the hashed page table rather than the software `AddressSpace`. The negative case leaves the second PTE absent and verifies the first PTE's R/C bits remain clear after preflight rejection. The positive case maps the second virtual page to a non-contiguous physical frame, validates each page with `AddressSpaceMemoryBus::translate(..., update_reference_bits=false)`, then executes three guest `STW` instructions and verifies scattered big-endian frame data plus R and C set on both PTEs. The preflight is software-handler logic; the individual stores still update architectural reference/change metadata. Source-only; not compiled or executed.

- HTAB cross-page `STMW`/`LMW` exception regressions also seed DSISR with stale all-ones state before fault delivery: the store case must publish the store-operation syndrome (`0x02000000`), while the load case must clear it to zero. These assertions verify syndrome replacement on both paths; source-only until the test target is built and run.

HTAB exception-frame preflight permission negatives: the guest exception-frame preflight regression now covers two later-page denials while keeping the first page writable under the selected key. With problem state and Kp set, the second page's PP=00 mapping rejects the frame. With supervisor state and Ks set, the second page's PP=01 mapping rejects the store while the first page remains writable (PP=10). Both cases assert the first PTE's R/C metadata remains unchanged because preflight calls translation with reference-bit updates disabled. The positive path restores an allowed PP=10 mapping and verifies the subsequent guest stores set R/C on both PTEs. Source-only; not compiled or executed.


## Resultado estruturado de tradução guest — 24/12/2026

- AddressSpaceMemoryBus::translate_detailed() acrescenta um resultado estruturado com endereço efetivo, comprimento, tipo de acesso (leitura/escrita/execução), MemoryResult e endereço físico quando disponível.
- Regressões de fonte cobrem a preservação de PermissionDenied para escrita negada pela chave de problema/PP e para fetch bloqueado por execute-inhibit no caminho HTAB.
- Esta é uma primeira camada de diagnóstico; os callbacks legados ainda retornam bool, e a entrega de exceção ainda não consome esse registro. Não declarar DSISR detalhado concluído.
- Validação: testes adicionados ao código-fonte, ainda sem build/execução confirmados nesta branch. Nenhum critério formal é aceito por esta alteração.


## Xenon — remapeamento HTAB após pré-validação de software (24/12/2026)

- `powerpc_exception_delivery_tests` agora pré-valida duas páginas graváveis com `AddressSpaceMemoryBus::translate(..., update_reference_bits=false)` e aquece a tradução da segunda página.
- O teste altera diretamente o PTE1 da segunda página para outro frame físico depois da pré-validação. A gravação subsequente pelo callback do barramento deve observar a nova geração do mapeamento e escrever no frame novo, não no frame antigo armazenado no TLB de software.
- Verifica o endereço físico atualizado e compara os bytes dos dois frames para detectar uso de tradução obsoleta.
- Isso cobre remapeamento entre pré-validação e transferência em execução sequencial; não prova segurança contra remapeamento concorrente entre a tradução efetiva e a escrita física.
- Teste-fonte adicionado, mas não compilado nem executado. Nenhuma validação de CI foi confirmada.


## Propagação de falhas detalhadas até a exceção — 24/12/2026

- MemoryAccess agora oferece um callback opcional para consultar o último resultado detalhado do barramento; o campo foi acrescentado ao fim da estrutura para preservar inicializadores agregados anteriores.
- AddressSpaceMemoryBus registra falhas de leitura, escrita e fetch com endereço efetivo, comprimento, tipo de acesso e MemoryResult. A investigação percorre as páginas em ordem para localizar a primeira tradução/permite negada que falhou.
- execute_with_exception_delivery aceita um parâmetro de saída opcional e propaga esse resultado quando ocorre MemoryFault. O DAR arquitetural permanece no fluxo existente; a nova informação diagnóstica não inventa bits de causa para DSISR.
- Testes de fonte cobrem escrita HTAB negada por permissão, fetch negado por execute-inhibit e propagação da falha de escrita até o wrapper de exceção.
- Limitação: falhas de operação física posteriores a uma tradução bem-sucedida ainda são classificadas conservadoramente como Unmapped quando a API de baixo nível não expõe causa mais específica. O callback de reserva atômica ainda não atualiza esse registro.
- Validação: alterações e testes estão no branch, mas não há build, execução de testes ou CI confirmados para este head. Nenhum critério formal foi aceito.


## Diagnóstico no caminho de instruction fetch — 24/12/2026

- fetch_and_execute_with_exception_delivery() aceita agora um resultado diagnóstico opcional e o preenche quando o fetch falha, antes de entregar a exceção de instruction storage (vetor 0x400).
- O resultado mantém o endereço efetivo da busca, tamanho, tipo Execute e causa retornada pelo barramento; o SRR0 continua registrando o PC da instrução que não pôde ser buscada.
- Regressão de fonte cobre execute-inhibit no segmento HTAB e verifica vetor, SRR0 e PermissionDenied propagado. O teste não demonstra ainda todos os caminhos de falha física ou o comportamento completo de ISI em hardware.
- Validação: fonte e teste adicionados; sem build, execução de testes ou CI confirmados. Nenhum critério formal foi aceito.


## Causa precisa preservada no ponto da operação física — 24/12/2026

- read_guest() e write_guest() agora gravam o MemoryResult retornado pela tradução ou pela operação de PhysicalMemory no momento em que a etapa falha, incluindo endereço efetivo do trecho e endereço físico quando conhecido.
- Os callbacks de leitura/escrita/fetch deixaram de sobrescrever o resultado com Unmapped e de depender exclusivamente de uma segunda sondagem após a falha; isso reduz a possibilidade de perder a causa original caso o estado de mapeamento mude entre a operação e o diagnóstico.
- Falhas de staging/alocação são representadas conservadoramente como Unmapped porque MemoryResult ainda não possui um valor OutOfMemory. Não é uma classificação arquitetural definitiva.
- A validação HTAB ainda usa preflight e, em falhas desse preflight, uma sondagem diagnóstica para localizar o trecho; o caminho pode ser refinado para retornar o resultado diretamente sem nova tradução.
- Testes previamente adicionados cobrem PermissionDenied no callback de store/fetch e sua propagação até exceções; esta alteração não foi compilada nem executada. Nenhuma CI foi observada para o head.

## Xenon — revogação de permissão HTAB após pré-validação (24/12/2026)

- `powerpc_exception_delivery_tests` agora pré-valida uma página gravável com atualização R/C desativada e aquece a tradução de escrita no TLB de software.
- Após a pré-validação, o teste altera PTE1 de PP=10 para PP=01 e ativa a chave de supervisor Ks. A gravação guest `STW` subsequente deve ser recusada, mesmo com a tradução anterior em cache.
- A regressão verifica exceção Data Storage (vetor `0x300`), SRR0 no PC da instrução, DAR no endereço efetivo, preservação do registrador-fonte e bytes físicos inalterados.
- A consulta posterior deve retornar `PermissionDenied`, confirmando que a permissão revogada não permanece utilizável no TLB.
- O cenário cobre alteração sequencial de PTE entre pré-validação e instrução de gravação; não prova atomicidade contra alterações concorrentes durante a própria tradução/transferência.
- Teste-fonte adicionado, ainda não compilado nem executado. Nenhuma execução de CI foi confirmada.

## Xenon — revogação HTAB durante gravação guest multi-página (24/12/2026)
- Complemento da regressão: após a falha de pré-validação, o teste lê PTE1 das duas páginas e confirma R=0 e C=0 em ambas. Assim, a página inicial não recebe atualização de referência/alteração apenas porque participou da pré-checagem; a página negada também não recebe metadados de acesso.


- `powerpc_exception_delivery_tests` agora prepara uma instrução `STSWI` de oito bytes que atravessa duas páginas virtuais mapeadas para frames físicos não contíguos.
- A pré-validação inicial aceita as duas páginas. Antes da instrução guest, o teste altera o PTE1 da segunda página de PP=10 para PP=01 e ativa Ks.
- A instrução deve falhar na pré-validação atual do barramento, antes de gravar qualquer fragmento físico. O teste verifica vetor Data Storage, SRR0, DAR, preservação dos registradores-fonte e bytes inalterados no prefixo da primeira página e na segunda página.
- Isso demonstra a proteção contra uma permissão revogada entre a pré-checagem do software e a transferência multi-página efetiva, no cenário sequencial. Não demonstra atomicidade contra mutação concorrente durante a própria transferência física.
- Teste-fonte adicionado, ainda sem compilação ou execução confirmada; CI não validada.



## Preflight HTAB com resultado detalhado direto — 24/12/2026

- validate_htab_range_detailed() percorre as páginas HTAB e retorna o primeiro GuestMemoryAccessResult que falha, preservando endereço efetivo do trecho, comprimento, tipo de acesso, MemoryResult e endereço físico quando disponível.
- read_guest() e write_guest() usam esse resultado diretamente no preflight HTAB; deixam de executar record_failed_access() e uma segunda tradução para redescobrir a causa do bloqueio.
- Testes de fonte ampliam o cenário cross-page: STMW e LMW com a segunda página sem permissão verificam que o diagnóstico aponta exatamente para a segunda página, seu frame físico e PermissionDenied, mantendo as verificações existentes de ausência de escrita parcial e publicação parcial de GPRs.
- Limitação: o preflight e a transferência continuam sendo fases separadas; a coerência sob remapeamento concorrente ainda exige sincronização/geração de mapeamento adequada. Não é uma prova de atomicidade multi-thread.
- Validação: teste e implementação estão no branch, mas não foram compilados nem executados; nenhum workflow/status de CI foi encontrado para o head consultado.


## DAR baseado no trecho efetivamente defeituoso — 24/12/2026

- `execute_with_exception_delivery()` agora consome `GuestMemoryAccessResult` mesmo quando o chamador não solicita o parâmetro de diagnóstico, e usa o endereço efetivo do primeiro trecho que falhou para preencher DAR na exceção Data Storage.
- Em operações HTAB que atravessam páginas, o diagnóstico detalhado do preflight identifica a segunda página protegida; os testes de `STMW` e `LMW` verificam o endereço, o tipo de acesso, `PermissionDenied` e a correspondência entre o endereço reportado e DAR.
- A mudança não inventa novos bits de DSISR: apenas o indicador de operação de armazenamento já existente continua sendo definido. Códigos de causa/síndrome adicionais aguardam documentação arquitetural específica.
- Validação: testes-fonte e implementação publicados; ainda sem compilação, execução ou evidência de CI.

## Xenon — gravação multi-página bem-sucedida e bits R/C HTAB (24/12/2026)

- `powerpc_exception_delivery_tests` agora inclui o caminho positivo complementar à revogação de permissão: `STSWI` grava oito bytes atravessando duas páginas virtuais mapeadas para frames físicos não contíguos.
- O teste pré-valida cada página separadamente com `update_reference_bits=false`, confirma R/C inicialmente limpos, executa a instrução e verifica os quatro bytes em cada frame físico.
- Após o sucesso, ambos os PTE1 devem apresentar R=1 e C=1, pois as duas páginas foram efetivamente usadas para escrita.
- A regressão complementa o cenário negativo, no qual uma falha de pré-validação mantém os bits R/C limpos nas duas páginas.
- Teste-fonte adicionado; compilação, execução e CI ainda não confirmadas.



## DSISR: direção do acesso baseada no resultado do barramento — 24/12/2026

- `execute_with_exception_delivery()` continua usando a classificação de opcode como fallback para acessos sem diagnóstico estruturado, mas agora prioriza `GuestMemoryAccessResult.access` quando o barramento informa uma falha precisa com comprimento não zero.
- Isso evita depender exclusivamente de listas manuais de opcodes para decidir o indicador DSISR de armazenamento e abrange instruções indexadas e operações de ponto flutuante quando o callback fornece o tipo real de acesso.
- Os testes HTAB cross-page existentes verificam o caminho estruturado para escrita (`STMW`, DSISR `0x02000000`) e leitura (`LMW`, DSISR zero), além de DAR/endereço e ausência de publicação parcial.
- Não foram adicionados bits de causa DSISR sem referência arquitetural confirmada. Validação permanece source-only: não compilado, não executado e sem CI reportado.

## Xenon — pré-validação das escritas de metadados R/C do HTAB (24/12/2026)

- PowerPcHashedPageTable::validate_mark_access valida se a palavra PTE1 pode receber os bits R/C sem alterá-la.
- A tradução HTAB em modo de pré-validação agora verifica também a permissão de escrita do PTE1 que será atualizado. Isso é aplicado página a página antes de read_guest/write_guest iniciar a transferência.
- Novo teste de instrução STSWI atravessa duas páginas virtuais não contíguas cujos PTEs ficam em páginas físicas diferentes do HTAB. A primeira PTE1 é gravável e a segunda é somente leitura.
- O teste espera falha de armazenamento antes da transferência e verifica que os bytes físicos de ambas as páginas permanecem intactos e que R/C continuam limpos nas duas PTEs.
- A alteração protege contra atualização parcial de metadados R/C em pré-validações multi-página. A garantia continua limitada ao contrato single-owner de PhysicalMemory; não é uma transação concorrente contra remapeamento externo.
- Código e teste-fonte adicionados; compilação, execução e CI ainda não confirmadas.



## Diagnósticos de memória sem estado obsoleto — 24/12/2026

- `MemoryAccess` passa a oferecer callback opcional para limpar o último resultado de acesso. `AddressSpaceMemoryBus::callbacks()` implementa a limpeza sem alocação e sem alterar o estado da memória convidada.
- `execute_with_exception_delivery()` e `fetch_and_execute_with_exception_delivery()` limpam o diagnóstico anterior antes de iniciar uma nova operação. Assim, uma falha anterior não pode ser confundida com a falha atual quando um callback está ausente ou retorna antes de acessar o barramento.
- Regressão adicionada: injeta um diagnóstico anterior `Write/PermissionDenied`, remove o callback de leitura e confirma que a falha atual não herda o resultado anterior; o resultado fica conservadoramente `Unmapped`, sem comprimento de acesso.
- Compatibilidade: o novo callback é um campo final opcional de `MemoryAccess`; agregados antigos continuam podendo omiti-lo. A limpeza só ocorre quando o callback está disponível.
- Validação: código e teste-fonte publicados; ainda não compilados nem executados. Sem evidência de CI no PR.

## Xenon — leitura multi-página e pré-validação do bit R do HTAB (24/12/2026)

- Novo teste de instrução LSWI cruza duas páginas virtuais mapeadas para frames físicos não contíguos; as PTEs ficam em páginas físicas distintas do HTAB.
- A segunda PTE1 é configurada como somente leitura. Como a leitura dos dados exige marcar R em cada PTE, a pré-validação deve detectar que não será possível atualizar a segunda PTE1 antes de publicar os registradores de destino.
- O teste verifica exceção de armazenamento, preservação dos GPRs de destino, dados físicos originais e bits R/C limpos nas duas PTEs.
- Complementa o teste STSWI de escrita multi-página: agora a pré-validação de metadados cobre os bits R em leituras e R/C em gravações.
- Teste-fonte adicionado; compilação, execução e CI ainda não confirmadas.

## Xenon — LSWI multi-página: atualização positiva de R (24/12/2026)

- Acrescentado cenário positivo de LSWI via HTAB: oito bytes são lidos de dois frames físicos não contíguos e carregados em r8/r9.
- O teste verifica que as duas PTEs começam com R/C limpos e terminam com R=1 e C=0, refletindo uma leitura bem-sucedida sem escrita.
- Em conjunto com o cenário negativo de PTE1 somente leitura, a cobertura verifica tanto a atualização correta de R quanto a falha antecipada sem publicação parcial dos registradores de destino.
- Testes-fonte adicionados; compilação, execução e CI ainda não confirmadas.


## Xenon — publicação transacional de leituras HTAB (25/12/2026)

- O caminho HTAB de `AddressSpaceMemoryBus::read_guest()` agora lê cada fragmento para um buffer temporário e só copia os bytes para o span do chamador depois que todas as leituras físicas terminam com sucesso.
- Se uma etapa posterior falhar, o buffer de saída do host permanece intacto; a falha mantém o endereço efetivo, o tipo de acesso e o `MemoryResult` registrados pelo barramento.
- Regressão direta em `powerpc_exception_delivery_tests`: leitura de oito bytes atravessando duas páginas HTAB não contíguas, com a segunda PTE1 sem permissão de leitura para atualizar R. O teste verifica que o destino preenchido com sentinelas não é parcialmente publicado e que o diagnóstico aponta para a segunda página com `PermissionDenied`.
- Limite: a regressão cobre rejeição no preflight; não injeta uma falha física tardia concorrente entre preflight e transferência. O buffer temporário também protege esse caminho tardio, mas ele não foi exercitado por este teste.
- Validação: implementação e teste-fonte publicados; não compilados nem executados. Nenhuma aprovação de CI ou compatibilidade com jogos foi demonstrada.

## Xenon — permissão de metadados PTE com tradução em cache (25/12/2026)

- Adicionado teste de regressão em `powerpc_interpreter_tests` para uma tradução HTAB já armazenada no cache cujo PTE1 ainda tem R/C zerados.
- O teste aquece a tradução sem atualizar R/C, altera a página física que contém o PTE1 para somente leitura e repete a tradução pelo mesmo cache.
- A operação deve retornar `PermissionDenied`, sem alterar os bits R/C; após restaurar a permissão de escrita, a mesma tradução em cache deve voltar a ser aceita.
- O cenário verifica que o caminho de cache não contorna a validação da escrita de metadados R/C. Não comprova invalidação geral de TLB, execução completa de instruções convidadas nem comportamento concorrente.
- **Estado da evidência:** teste-fonte adicionado; ainda não compilado nem executado. Nenhum resultado de CI é inferido.


## Xenon — DAR preciso em falha HTAB de LSWI (25/12/2026)

- Reforçado o cenário negativo de LSWI que atravessa duas páginas HTAB: a primeira página é válida e a segunda nega a atualização do bit R.
- O teste agora solicita o `GuestMemoryAccessResult` e exige que DAR e o endereço efetivo reportado apontem para a segunda página, com comprimento de quatro bytes, acesso `Read` e `PermissionDenied`.
- Isso alinha o teste LSWI antigo à semântica de primeiro trecho efetivamente defeituoso já coberta por STMW/LMW; não altera a implementação de entrega de exceção.
- Validação: teste-fonte atualizado; não compilado nem executado. Nenhuma execução de CI foi encontrada.


## XEX/PE — alinhamento do ponto de entrada PowerPC (25/12/2026)

- `XexPeMapper` agora rejeita `selected_entry_rva` que não seja múltiplo de quatro, antes de preparar ou gravar a imagem na RAM convidada.
- A falha usa `PeMapError::InvalidEntryPoint`, a mesma classificação aplicada a pontos de entrada fora de seções executáveis.
- Regressão adicionada com RVA `0x1001`, dentro da seção `.text`: o mapeamento deve falhar e preservar os bytes sentinela no destino físico.
- Escopo: valida alinhamento arquitetural de instruções PowerPC; não valida assinatura RSA, imports completos, boot de título comercial ou compatibilidade.
- Validação: código e teste-fonte publicados; não compilados nem executados. CI continua sem execução/status associado ao head consultado.

## Xenon — permissões físicas de dados com tradução HTAB em cache (25/12/2026)

- Estendido o teste de cache HTAB para uma página de dados mapeada em frame físico independente da região do HTAB.
- Depois de uma leitura bem-sucedida atualizar PTE1.R, o teste remove a permissão física de leitura do frame de dados e repete a leitura pelo mesmo endereço virtual.
- A leitura deve falhar enquanto o frame estiver sem permissão de leitura; ao restaurar as permissões, deve voltar a funcionar sem uma nova busca HTAB, confirmada pelo contador de lookups.
- Isso verifica a revalidação das permissões físicas no caminho de tradução em cache, sem exigir invalidação global do cache para uma alteração de permissões.
- **Estado da evidência:** teste-fonte adicionado; ainda não compilado nem executado. Não há resultado de CI associado.


## XEX/PE — prevenção de páginas físicas RWX por união de seções (25/12/2026)

- O mapeador aplica permissões em granularidade de página física (4 KiB). Se uma seção RX e outra RW ocuparem partes diferentes da mesma página, a união ingênua das flags produziria uma página RWX.
- Agora o mapeador rejeita a imagem com `InvalidSectionTable` quando a combinação de permissões de uma página contém simultaneamente Write e Execute.
- Regressão: adiciona uma seção `.data` RW no RVA `0x1100`, compartilhando a página de 4 KiB com a seção `.text` RX em `0x1000`; espera rejeição e preservação dos bytes sentinela da RAM.
- Limite: é uma política conservadora para o modelo atual de permissões físicas por página; não implementa subpáginas ou permissões por região.
- Validação: implementação e teste-fonte publicados; não compilados nem executados. Não há CI confirmado.

## Xenon — permissão física de execução com tradução HTAB em cache (25/12/2026)

- Adicionado cenário de fetch de instrução pelo callback real de `AddressSpaceMemoryBus`, usando uma tradução HTAB previamente armazenada em cache.
- O teste primeiro busca uma instrução em frame físico executável; em seguida remove somente a permissão física Execute e exige que o fetch falhe com `PermissionDenied`, sem depender de uma nova caminhada HTAB.
- Ao restaurar Execute, o fetch deve voltar a entregar os mesmos bytes, mantendo o número de lookups HTAB inalterado.
- O cenário cobre a permissão física do frame de destino, não o bit N do registrador de segmento (que possui testes separados), nem uma execução completa do fluxo de exceções de instrução.
- **Estado da evidência:** teste-fonte adicionado; ainda não compilado nem executado. Nenhum resultado de CI é inferido.


### PE relocation target section validation

- The PE mapper now accepts a HIGHLOW relocation target only when its complete four-byte span is contained in one declared section's virtual range (using the mapper's existing `max(VirtualSize, SizeOfRawData)` span convention).
- A target that merely falls inside `SizeOfImage` but points into headers, an alignment gap, or across a section boundary is rejected as `InvalidRelocations` before the staged image is committed to guest memory.
- Added a regression case for a relocation targeting the first byte after the PE headers; it checks both the error and preservation of destination-memory sentinel bytes.
- The test is authored but has not been compiled or executed in this workflow. No CI result or validated build is claimed.


### PE base-relocation block page validation

- Each base-relocation block's `VirtualAddress` is now required to be 4 KiB aligned and strictly inside `SizeOfImage`, matching the PE block format before its 12-bit entry offsets are interpreted.
- An unaligned or out-of-image block page is rejected as `InvalidRelocations` before any staged image bytes are committed.
- Added a regression case with page RVA `0x1001`; it verifies the error and preservation of destination-memory sentinel bytes.
- The test is authored but has not been compiled or executed. No CI run or validated build is claimed.

## Xenon — revogação física de Execute e exceção de armazenamento (25/12/2026)

- O teste integrado usa uma página HTAB cuja tradução já está em cache e busca bytes de instrução pelo callback real de fetch.
- Depois remove a permissão física `Execute` do frame, mantendo leitura e escrita. O fetch deve falhar apesar da tradução em cache.
- A falha é encaminhada por `fetch_and_execute_with_exception_delivery`: exige exceção de armazenamento de instrução (vetor `0x400`), `SRR0` no PC defeituoso, endereço efetivo correto e causa `PermissionDenied` para acesso `Execute`.
- Ao restaurar `Execute`, o fetch deve recuperar os mesmos bytes sem nova caminhada HTAB.
- Esse teste cobre a permissão física do frame; não substitui testes de bit N do segmento, permissões PP/ks/kp, nem execução de jogos.
- **Estado da evidência:** teste-fonte adicionado; não compilado nem executado. Sem resultado de CI confirmado.


### Duplicate PE base-relocation target rejection

- The mapper tracks HIGHLOW target RVAs for the duration of a relocation transaction and rejects a second relocation entry that targets the same four-byte word, including duplicates appearing in separate relocation blocks.
- This prevents applying the image-base delta repeatedly to a single guest pointer.
- Added a regression case with two HIGHLOW entries targeting RVA `0x1020`; it expects `InvalidRelocations` and verifies that destination RAM remains unchanged.
- The regression test is authored but has not been compiled or executed. No CI run or validated build is claimed.


- XEX/PE relocation parser: relocation block sizes must be DWORD-aligned; the valid fixture now includes an ABSOLUTE padding entry, and a non-aligned block regression verifies `InvalidRelocations` with destination RAM unchanged. Test authored; compilation/execution still pending.

- XEX/PE relocation directory range must fit wholly inside one declared section, not just `SizeOfImage`; regression covers a directory placed in an unmapped image gap and checks atomic rejection. Test authored; execution/build remain unverified.


## Xenon — fetch sequencial no limite entre páginas HTAB (25/12/2026)

- Novo teste executa uma instrução PowerPC no último endereço alinhado de uma página virtual HTAB.
- A instrução avança o PC para a página virtual seguinte, mapeada para outro frame físico sem permissão Execute.
- O fetch seguinte deve falhar com exceção de armazenamento de instrução, vetor `0x400`, SRR0 e DAR iguais ao endereço da segunda página, além de diagnóstico `Execute/PermissionDenied`.
- O cenário verifica a transição sequencial entre páginas; não representa uma instrução de quatro bytes desalinhada atravessando páginas, pois instruções PowerPC são alinhadas em quatro bytes.
- Teste-fonte adicionado; compilação e execução ainda não confirmadas. Não há aprovação de CI inferida.



### XEX/PE relocation directory structural boundaries

- The relocation directory size is now required to be DWORD-aligned before parsing.
- Regression coverage now includes a directory that declares only the 8-byte block header while the block declares a 12-byte body, a valid 12-byte block followed by a 4-byte trailing fragment, and a 13-byte non-DWORD-aligned directory.
- Each malformed case expects `InvalidRelocations` and verifies that destination RAM retains its sentinel bytes, proving rejection before image commit.
- The parser already bounded each block against the remaining directory span; this change makes the directory-level alignment invariant explicit and records the truncation/trailing-fragment cases.
- Tests are authored but not compiled or executed. No build or CI success is claimed.


## Xenon — remapeamento HTAB entre instruções sequenciais (25/12/2026)

- O teste aquece a tradução executável da segunda página virtual antes de executar a instrução final da primeira página.
- Entre as duas instruções, reescreve PTE1 para um frame físico diferente e remove Execute desse novo frame.
- O fetch subsequente precisa observar a nova geração de mapeamento, falhar com `PermissionDenied` para `Access::Execute` e entregar exceção de armazenamento de instrução no vetor `0x400`, com SRR0/DAR no endereço da segunda página.
- A verificação confirma que a caminhada HTAB ocorre novamente após o remapeamento. É um teste-fonte; compilação, execução e CI ainda não foram comprovados.



### XEX/PE relocation metadata must be source-backed

- In conventional `RawSections` mode, the relocation directory must fit inside the section's declared raw-data range; a directory that exists only in the virtual zero-fill tail is rejected.
- In `MemoryImage` mode, the directory must be present at its RVA in the transformed input buffer as well as inside the section's mapped span.
- Added an atomic-rejection regression where the section has a larger virtual size than raw size and the relocation directory falls into the zero-filled tail.
- This validation distinguishes initialized PE metadata from bytes synthesized as zero during section mapping. Test authored; compilation, execution, and CI remain unverified.


## Xenon — invalidação seletiva do cache HTAB por página física de PTE (25/12/2026)

- Novo teste cria duas traduções cujas estruturas PTE1 residem em páginas físicas de metadados distintas.
- Aquece ambas as entradas do cache, altera somente o PTE1 da primeira tradução e confirma que ela é refeita e aponta para o novo frame físico.
- Em seguida, acessa a segunda tradução e verifica que o contador de caminhadas HTAB não aumenta: sua entrada independente permaneceu em cache.
- Isso valida a granularidade de invalidação por página física que contém o PTE, não uma invalidação global para qualquer escrita na RAM.
- Teste-fonte adicionado; compilação, execução e CI permanecem sem comprovação.



### XEX/PE relocation targets must be source-backed

- A HIGHLOW relocation target must fit wholly inside initialized section bytes. In RawSections mode, the four-byte target word must be within SizeOfRawData, not only the larger virtual span; in MemoryImage mode, all four bytes must exist at the target RVA in the transformed input.
- This prevents rebasing a zero-filled word in a section's virtual tail into a nonzero guest pointer.
- Added an atomic-rejection regression with a relocation directory in initialized raw bytes and its HIGHLOW target in the section's virtual zero-fill tail. The test checks InvalidRelocations and unchanged destination RAM.
- Test authored; compilation, execution, and CI remain unverified.


### XEX/PE page-mapping base alignment

- The PE mapper now requires both the physical destination base and guest virtual image base to be aligned to the 4 KiB page size used by AddressSpace.
- Misaligned placement is rejected as InvalidImageRange before staging or writing guest RAM, preventing a loader result whose page mappings would later fail AddressSpace::map_pages alignment checks after the image bytes had already been committed.
- Added separate physical-base and guest-base misalignment regressions; each verifies the error and unchanged destination sentinel bytes.
- Tests authored; compilation, execution, and CI remain unverified.


### PE mapper result construction before guest-memory publication

- The mapper now fills and reserves the complete page_mappings result before writing image bytes or changing physical page permissions.
- This closes an exception-safety gap where allocation of the returned mapping vector could previously fail after guest RAM had already been modified.
- The successful fixture now verifies the exact header and executable-page virtual/physical pairs and permissions, and confirms that zero-permission image gaps are omitted.
- This is a source-level ordering and regression-coverage improvement. Tests have not been compiled or executed; no build or CI success is claimed.


## Xenon — invalidação de tradução HTAB quando PTE0.Valid é limpo (25/12/2026)

- Expande o teste de invalidação seletiva: após remapear PTE1, limpa PTE0.Valid da primeira página.
- O acesso seguinte precisa provocar nova caminhada HTAB e retornar `Unmapped`, em vez de reutilizar a tradução antiga.
- A tradução independente, armazenada em outra página física de metadados PTE, continua acessível sem nova caminhada.
- O teste cobre invalidação do cache por mudança na página física do PTE e a rejeição de uma entrada agora inválida. É teste-fonte; compilação, execução e CI não foram confirmados.



### Transactional preflight for staged XEX image publication

- Extracted the staged-image commit into XexImageLoader::commit_staged_image. It checks the complete source and destination ranges and collects all staged page permissions before the first destination write.
- An undersized destination is rejected before bytes or page permissions change; a success-path regression verifies both image bytes and page permissions are published.
- This protects the import-bearing loader's staged commit path from partial publication caused by a late destination-range or missing source-page-permission failure. It does not claim thread-safe atomicity against concurrent mutation of PhysicalMemory.
- Regression tests are authored only. Compilation, execution, CI, and real-game loading remain unverified.


## Xenon — colisão HTAB primária/secundária e cache de PTE secundário (26/12/2026)

- O teste preenche os oito slots do grupo hash primário e força uma tradução a ser inserida no grupo secundário.
- Confirma que a caminhada HTAB identifica a entrada como secundária.
- Aquece essa tradução e outra entrada independente, localizada em página física distinta de metadados PTE.
- Reescreve PTE1 da entrada secundária e verifica que ela é refeita e passa a apontar para o novo frame; a entrada independente permanece em cache.
- Limpa PTE0.Valid da entrada secundária e confirma que o acesso passa a retornar `Unmapped`, sem invalidar a entrada independente.
- Cobertura adicionada como teste-fonte. Compilação, execução e CI não foram confirmados.



## XEX — garantia de publicação final do AddressSpace (26/12/2026)

- Após o commit dos bytes e permissões físicas da imagem, o loader publica a tabela de páginas preparada por meio de move-assignment de `AddressSpace`.
- Foi adicionada uma asserção de compilação (`std::is_nothrow_move_assignable_v`) no ponto de commit e no teste do loader. Isso torna explícito que a última etapa não pode lançar exceção nem exigir uma nova alocação depois da publicação física.
- A tabela temporária continua sendo construída e validada antes do commit físico; conflitos de VA e falhas de alocação em `map_pages` permanecem no estágio privado.
- Limite: isso não oferece atomicidade contra mutações concorrentes sem sincronização externa; também não comprova que o código compila ou executa.
- Código e teste-fonte publicados; compilação, execução e CI ainda não confirmadas.


## Xenon — capacidade e substituição circular do cache HTAB (26/12/2026)

- Adiciona 65 páginas efetivas mapeadas para exercitar o cache de traduções de 64 entradas.
- Aquece as 64 posições e acessa a 65ª página, verificando uma nova caminhada HTAB.
- Confirma que a segunda entrada mais antiga continua em cache, enquanto a primeira foi substituída.
- Após recarregar a primeira, confirma que a substituição circular avança para a segunda posição.
- O teste verifica a política round-robin observável por meio do contador de caminhadas HTAB. Teste-fonte adicionado; compilação, execução e CI não foram confirmados.



## AddressSpace — pré-validação de mapeamentos em lote (26/12/2026)

- Foram adicionadas regressões para quatro rejeições de `AddressSpace::map_pages`: VA já ocupado por página, VA coberto por BAT, VA duplicado no próprio lote e permissões inválidas.
- Cada caso verifica que nenhuma página anterior do lote foi parcialmente instalada; nos conflitos com estado preexistente, a tradução/mapeamento original permanece intacto.
- A implementação já faz a validação completa e reserva a capacidade antes de inserir entradas; esta etapa acrescenta cobertura explícita para a garantia usada pelo estágio privado do loader XEX.
- Código de teste publicado. Compilação, execução e CI não foram confirmadas; não declarar regressões aprovadas até execução real.


## Xenon — reconfiguração SDR1 e invalidação do cache HTAB (26/12/2026)

- Aquece uma tradução na tabela HTAB original, configurada em base física 0x10000.
- Envia SDR1 malformado e verifica `AlignmentFault`, preservando a tradução e o acesso à tabela ativa.
- Prepara uma segunda HTAB em base física distinta (0x20000), com a mesma VA/VSID apontando para outro frame.
- Reconfigura o barramento por SDR1 válido e verifica incremento da geração de configuração, limpeza de todas as entradas em cache e leitura dos dados do novo frame após nova caminhada.
- Teste-fonte adicionado; compilação, execução e CI ainda não foram confirmados.



## XEX — publicação de mapeamentos virtuais para imagens sem imports (26/12/2026)

- Quando `load_validated` recebe um `AddressSpace`, imagens XEX sem bibliotecas de importação também são preparadas em RAM física temporária e em uma cópia privada da tabela de páginas.
- O lote `mapped.page_mappings` é validado no espaço privado; somente depois do commit físico bem-sucedido a tabela preparada é publicada por move-assignment sem exceção.
- Isso corrige o caminho em que uma imagem sem imports podia ter seus bytes mapeados, mas não deixava suas traduções virtuais disponíveis no `AddressSpace` fornecido.
- Chamadas sem `AddressSpace` mantêm o caminho legado direto. O caminho com imports mantém a resolução e o commit transacional existentes.
- Alteração de código publicada; ainda não há teste específico executado, compilação, CI ou boot de jogo confirmado. Atomicidade contra mutações concorrentes continua dependendo de sincronização externa.


## Xenon — limites físicos e sobreposição da HTAB (26/12/2026)

- Testa uma HTAB mínima de 64 KiB posicionada em `0xF0000`, terminando exatamente no limite de 1 MiB de RAM física.
- Insere e percorre um PTE nessa região final.
- Verifica intervalos que atravessam o início da HTAB, intervalos adjacentes ao fim, comprimento zero e overflow de endereço; overflow é tratado conservadoramente como sobreposição.
- Rejeita SDR1 com máscara contígua que solicita 32.768 grupos (2 MiB) em RAM de 1 MiB, sem alterar a geração nem a tabela ativa.
- Aceita HTAB de 2.048 grupos (128 KiB) em `0xE0000`, também terminando exatamente no limite físico.
- Teste-fonte adicionado; compilação, execução e CI não foram confirmados.



## XEX — teste da publicação transacional de mapeamentos sem imports (26/12/2026)

- Extraída a operação `commit_staged_image_with_mappings`: primeiro restaura uma cópia privada do AddressSpace e valida o lote de traduções; depois publica bytes/permissões físicas; por último troca a tabela de páginas por move-assignment sem exceção.
- Regressão de conflito: um VA já ocupado rejeita a publicação e verifica que os bytes físicos sentinela e a tradução anterior permanecem intactos.
- Regressão de sucesso: confirma bytes/instrução no destino físico, tradução executável no novo VA e preservação de um mapeamento virtual preexistente não conflitante.
- O caminho sem imports de `load_validated` agora usa essa operação comum. Os testes foram adicionados ao fonte, mas ainda não foram compilados ou executados; CI e boot de jogos continuam sem comprovação. Não há garantia de atomicidade perante mutações concorrentes sem sincronização externa.


## Xenon — escrita guest na região física da HTAB (26/12/2026)

- Cria uma tradução guest que aponta para a própria região física da HTAB.
- Localiza um slot PTE ainda inválido e executa uma instrução guest `STW` para alterar apenas seu PTE1, mantendo PTE0.Valid limpo.
- Confirma que a escrita guest foi aceita, que os bytes de metadados foram atualizados e que o slot não se tornou uma tradução válida.
- Verifica que qualquer escrita física sobreposta à HTAB invalida todas as entradas do cache de traduções; o próximo acesso precisa realizar nova caminhada.
- Isso documenta a política atual: a região HTAB não é globalmente somente-leitura para o guest; escritas são permitidas se a tradução/permissões autorizarem, com invalidação do cache para manter coerência.
- Teste-fonte adicionado; compilação, execução e CI não foram confirmados.


## Xenon — mutações guest de PTE0.Valid, PTE1.RPN e PP (26/12/2026)

- Cria dois mapeamentos guest para a página física que contém a HTAB: um mapeamento-alvo e um alias de escrita.
- Executa `STW` pelo alias para alterar o PTE1 ativo do mapeamento-alvo, trocando seu RPN para outro frame físico.
- Confirma que a tradução seguinte alcança os dados do novo frame e que a entrada em cache não é reutilizada.
- Altera PP de 2 para 1 e verifica que uma tradução de escrita com chave de supervisor ativa é negada.
- Limpa PTE0.Valid por meio do alias e confirma que o mapeamento passa a ser `Unmapped`, sem reaproveitamento de tradução antiga.
- Teste de integração guest-instruction adicionado; compilação, execução e CI não foram confirmados.



## XEX — rollback do commit combinado após falha física (26/12/2026)

- Nova regressão chama `commit_staged_image_with_mappings` com uma RAM de destino menor que o intervalo da imagem, depois que o lote de mapeamentos virtuais já foi preparado na cópia privada.
- Espera `OutOfRange` e verifica que os bytes sentinela e as permissões físicas continuam iguais, que o novo VA permanece `Unmapped` e que um mapeamento virtual preexistente continua válido.
- O cenário cobre a falha de pré-validação física após a preparação do AddressSpace privado; não testa falha real de alocação nem mutações concorrentes.
- Teste-fonte publicado; compilação, execução e CI ainda não confirmadas.


## XEX — permissões virtuais e físicas como barreiras independentes (26/12/2026)

- Nova regressão publica duas páginas por `commit_staged_image_with_mappings` com permissões deliberadamente diferentes entre AddressSpace e RAM física.
- Página A: AddressSpace permite Read, mas a RAM permite Read+Execute; Execute deve ser negado pela camada virtual, enquanto Read e fetch físico permitido continuam funcionando.
- Página B: AddressSpace permite Read+Execute, mas a RAM permite somente Read; a tradução/fetch de Execute deve ser negada pela camada física.
- Também verifica que a escrita física comum continua negada em uma página somente leitura.
- O teste descreve a aplicação conjunta das duas camadas, não uma regra de igualdade obrigatória entre suas máscaras: a permissão efetiva é limitada pela camada mais restritiva.
- Teste-fonte publicado; compilação, execução e CI ainda não confirmadas.


## Xenon — escrita guest em PTE secundário da HTAB (26/12/2026)

- Força uma tradução-alvo para o grupo hash secundário ao preencher os oito slots do grupo primário.
- Mapeia por alias guest a página física que contém o PTE secundário ativo.
- Executa `STW` guest para alterar o RPN do PTE1 secundário, sem editar a HTAB pelo host.
- Confirma que a nova caminhada identifica o PTE como secundário e que a leitura seguinte alcança o frame físico substituto.
- O cenário complementa os testes anteriores de mutação guest em PTE primário, verificando também o caminho de coerência após escrita em entrada secundária.
- Teste-fonte adicionado; compilação, execução e CI ainda não foram confirmadas. Não há alegação de boot ou compatibilidade de jogos.


## Xenon — revogação guest de permissões e validade em PTE secundário (26/12/2026)

- Expande o teste de escrita guest no grupo hash secundário: após remapear o RPN, o guest altera PP no PTE1 por `STW`.
- Com Ks ativo no segmento-alvo, uma tradução de escrita subsequente deve retornar `PermissionDenied`.
- O guest então limpa PTE0.Valid via alias; a tradução de leitura subsequente deve retornar `Unmapped`, sem reutilizar o mapeamento anterior.
- Cobertura adicionada como teste-fonte. Compilação, execução e CI não foram confirmadas.


## XEX — publicação física atômica de bytes e permissões em múltiplas páginas (26/12/2026)

- `commit_staged_image` agora prepara descritores `PagePermissionRange` e delega a publicação a `PhysicalMemory::publish_backing_with_permissions`.
- A operação valida o intervalo de bytes e todos os intervalos de permissões antes da primeira mutação; bytes e máscaras físicas são então publicados pela mesma operação.
- Regressão de teste-fonte cobre uma imagem que começa no meio de uma página e termina em uma terceira página, verificando conteúdo, permissões distintas em cada página e incremento único dos contadores `write_generation` e `mapping_generation`.
- Isso é atomicidade contra falhas de validação de intervalo, não sincronização contra threads concorrentes; `PhysicalMemory` mantém seu contrato de proprietário único.
- Teste-fonte adicionado; compilação, execução e CI ainda não confirmadas.


## Xenon — interação entre PTE primário e secundário em escrita guest (26/12/2026)

- O teste de mutação guest de PTE secundário agora aquece também uma tradução independente do grupo primário.
- Após o guest executar `STW` sobre o PTE1 secundário, o teste volta a acessar a página primária e verifica que seus dados permanecem íntegros e que ocorre uma nova caminhada.
- Esse teste anterior registrava a política conservadora de flush global; ela foi substituída pela invalidação seletiva documentada abaixo, com geração por página física preservando a coerência.
- Teste-fonte adicionado; não compilado nem executado. CI não confirmado.


## XEX — rollback integral em falha tardia de faixa de permissões (26/12/2026)

- Novo teste chama diretamente `publish_backing_with_permissions` com uma primeira faixa física válida e uma segunda faixa fora dos limites da RAM.
- Espera `OutOfRange` e confirma que os bytes sentinela, a máscara de permissões da primeira página, `write_generation` e `mapping_generation` permanecem inalterados.
- O cenário verifica a pré-validação de todas as faixas antes da primeira mutação; não equivale a teste de concorrência.
- Teste-fonte publicado; compilação, execução e CI ainda não confirmadas.


## XEX — limites finais e descritores de permissão sobrepostos (26/12/2026)

- Novo teste verifica que faixas de permissão que cobrem a mesma página são aplicadas em ordem: o último descritor prevalece para aquela página física.
- Novo teste publica um byte exatamente no último endereço válido da RAM e confirma conteúdo e permissão da página final.
- Esses casos documentam o comportamento atual de `publish_backing_with_permissions`; a faixa de permissão é aplicada por página, não por subintervalo de bytes.
- Testes adicionados ao código-fonte; ainda sem compilação, execução ou CI confirmadas.


## Xenon — invalidação seletiva do cache HTAB após escrita guest (26/12/2026)

- A escrita guest que altera a HTAB não limpa mais indiscriminadamente todas as 64 entradas do cache.
- As entradas cujo PTE é diretamente atingido pelo intervalo escrito são marcadas inválidas.
- A geração por página física continua sendo a salvaguarda para outros PTEs localizados na mesma página de metadados: qualquer entrada dessa página falha na validação de geração e é refeita na próxima consulta.
- O teste de regressão exige que uma tradução primária independente, localizada em outra página física de PTE, continue em cache após a mutação guest de um PTE secundário; a tradução secundária alterada deve ser refeita.
- Isso reduz invalidações globais sem relaxar a coerência para escritas dentro da mesma página física de metadados.
- Teste-fonte adicionado; compilação, execução e CI ainda não confirmados.


## XEX — preflight dos destinos físicos dos mapeamentos (26/12/2026)

- Corrigido `commit_staged_image_with_mappings` para rejeitar qualquer mapeamento cuja página física completa não caiba na `PhysicalMemory` de destino.
- A validação ocorre antes de clonar/alterar o espaço virtual e antes de publicar bytes ou permissões da imagem.
- Regressão adicionada: destino da imagem válido, mas mapeamento aponta para a primeira página além do fim da RAM; espera `OutOfRange` e verifica preservação dos bytes, gerações de mutação e tradução anterior.
- Código e teste adicionados; compilação, execução e CI ainda não confirmadas.


## Xenon — escrita guest de PTE completo (PTE0 + PTE1) (26/12/2026)

- A regressão secundária agora inclui uma escrita guest de 8 bytes pelo alias, cobrindo o PTE inteiro em uma única operação.
- O teste verifica que a tradução secundária editada é refeita após a escrita e que uma tradução primária independente, armazenada em outra página física de metadados, continua em cache.
- A cobertura complementa o STW de 4 bytes já existente: exercita o intervalo completo PTE0/PTE1 e a invalidação seletiva após uma escrita mais larga.
- Teste-fonte publicado; compilação, execução e CI ainda não confirmadas.


## XEX — conflitos com janelas BAT existentes (26/12/2026)

- Corrigido o commit combinado para rejeitar mapeamentos de página XEX que se sobrepõem a uma janela BAT já instalada no espaço virtual.
- A verificação usa o snapshot do AddressSpace antes de publicar RAM. Isso evita sucesso aparente: a tradução prioriza BAT e poderia ocultar a página recém-mapeada.
- Regressão verifica rejeição, preservação dos bytes, manutenção da tradução BAT e manutenção de um mapeamento de página anterior.
- Código e teste adicionados; compilação, execução e CI ainda não confirmadas.


## Xenon — coerência entre PTEs na mesma página física de HTAB (26/12/2026)

- A regressão de escrita guest sobre PTE secundário agora também aquece uma tradução primária independente cujo PTE está na mesma página física de metadados.
- Após o STW guest alterar o PTE secundário, o teste exige nova caminhada para esse PTE primário vizinho, cobrindo a geração por página física.
- Em paralelo, a tradução primária localizada em outra página física continua elegível para cache hit.
- Isso valida a distinção entre invalidação direta do PTE tocado, invalidação indireta dos PTEs da mesma página física e preservação de entradas em páginas de metadados distintas.
- Teste-fonte publicado; compilação, execução e CI ainda não confirmadas.


## MMU — reprogramação de slot BAT ativo (26/12/2026)

- Adicionado teste de regressão para substituir uma BAT já ativa no mesmo índice, alterando simultaneamente a base física e as permissões.
- O cenário verifica que a tradução passa imediatamente para a nova base, que escrita é negada após tornar a BAT somente leitura e que o unmap remove a tradução.
- O teste cobre o contrato de invalidação de estado de tradução na reprogramação BAT; não foi compilado nem executado nesta etapa.


- Complemento da regressão de PTE secundário: após aquecer novamente uma tradução primária peer na mesma página física de metadados, um `STW` guest que limpa `PTE0.Valid` deve invalidar também essa tradução peer. O alvo passa a `Unmapped`; o peer continua acessível, mas exige nova caminhada HTAB. Teste-fonte adicionado em 26/12/2026; sem evidência de compilação/execução.


## MMU — permissões físicas com TLB aquecido (26/12/2026)

- Adicionado teste que aquece a tradução virtual e altera as permissões da página física sem remapear o endereço virtual.
- O teste cobre transições para somente leitura, leitura/execução e PAGE_NOACCESS, verificando leitura, escrita e execução em cada estado.
- Também verifica que as consultas continuam atingindo o cache de tradução enquanto a validação de permissões físicas reflete imediatamente as mudanças.
- Teste adicionado ao código, ainda sem compilação ou execução confirmada nesta etapa.

- Nova regressão de permissão HTAB (26/12/2026): o teste aquece uma tradução primária cujo PTE está na mesma página física do PTE secundário e executa `STW` guest para alterar o campo PP do PTE primário vizinho. Com a chave de supervisor configurada, a próxima tradução de escrita deve refazer a caminhada e retornar `PermissionDenied`; isso impede que a entrada de cache anterior contorne a revogação. Teste-fonte publicado; compilação, execução e CI não confirmadas.


## MMU — permissões físicas em acesso entre páginas (26/12/2026)

- Adicionado teste de intervalo de 16 bytes que começa no fim de uma página virtual e termina na página adjacente, com mapeamentos físicos contíguos.
- A segunda página física alterna entre somente leitura, leitura/execução e PAGE_NOACCESS; o teste verifica que leitura, escrita e execução respeitam essas permissões mesmo com as duas traduções previamente aquecidas no TLB.
- Teste-fonte publicado; compilação, execução e CI ainda não confirmadas.

- Complemento da matriz de permissões `PP=01` (26/12/2026): para o PTE primário peer e para o PTE secundário, após a escrita guest alterar PP com `Ks` supervisor ativo, o teste exige leitura permitida dos dados corretos e escrita negada. Isso distingue a política arquitetural de leitura/escrita de um simples bloqueio geral e verifica que a tradução em cache não contorna a mudança. Teste-fonte publicado; compilação/execução ainda não comprovadas.

- Matriz ampliada de permissões `PP=00` e `PP=11` (26/12/2026): testes guest `STW` alteram PTEs primários e secundários. Para `PP=00`, com `Ks` supervisor ativo, leitura e escrita são negadas; sem `Ks`, ambas são permitidas. Para `PP=11`, leitura é permitida e escrita negada com `Ks` ativo ou inativo. A cobertura complementa `PP=01` e verifica novamente a invalidação/reavaliação do cache após as escritas guest. Código-fonte adicionado; compilação, execução e CI não comprovadas.


## MMU — prioridade BAT em intervalos que atravessam páginas (26/12/2026)

- Corrigido `AddressSpace::translate_range`: cada página visitada agora verifica se está coberta por BAT antes de consultar o cache de páginas.
- A tradução de um intervalo que começa numa página comum e entra numa BAT passa a usar a base física e as permissões da BAT; uma entrada de página sombreada não pode ser exposta à CPU.
- Se o intervalo iniciado dentro da BAT ultrapassar o fim da janela, a operação retorna `Unmapped`; permissões da BAT são aplicadas também quando ela é encontrada no meio do intervalo.
- Regressão adicionada com mapeamento comum sombreado na segunda página: a tradução unitária confirma a prioridade BAT; a faixa cruzada deve rejeitar a falsa continuidade física e negar escrita na BAT somente-leitura.
- Código e teste-fonte publicados. Compilação, execução dos testes, CI e boot de jogos não foram confirmados.


## Xenon — chave Kp em estado problemário com PTEs HTAB em cache (26/12/2026)

- Expande a regressão de permissões guest em PTE primário e secundário para alternar o MSR para problem state e selecionar Kp, em vez de Ks.
- Com PP=01 e Kp=1, leitura permanece permitida e escrita é negada tanto no mapeamento secundário quanto no PTE primário peer.
- Com PP=01 e Kp=0, escrita volta a ser permitida nos dois mapeamentos.
- O cenário aquece as duas traduções antes da troca do estado/chave e confirma que as verificações de permissão não provocam novas caminhadas HTAB; valida a seleção de Kp pelo estado de problema e a reavaliação de permissões em cache, sem afirmar cobertura de concorrência.
- Teste-fonte publicado; compilação, execução e CI ainda não foram confirmadas.


## MMU — rejeição transacional de janelas BAT sobrepostas (26/12/2026)

- `AddressSpace::map_bat` agora rejeita uma nova janela que se sobreponha ao intervalo efetivo de qualquer outra BAT ativa.
- A validação ocorre antes de substituir o slot solicitado; uma tentativa conflitante retorna `PermissionDenied` e preserva integralmente a BAT anterior.
- Janelas adjacentes continuam permitidas. Teste-fonte cobre BAT duplicada, janela adjacente válida e tentativa de reprogramar um slot existente para sobrepor outro, verificando que as duas traduções originais permanecem corretas.
- A regra evita múltiplos BAT hits, tratados como erro de programação nos manuais PowerPC/Gekko. Referências: IBM PowerPC Architecture, seção 12.7; IBM Gekko User's Manual, seção 5.3.
- Código e teste-fonte publicados; compilação, execução dos testes, CI e boot de jogos não confirmados.


## Xenon — alteração guest de Ks/Kp via MTSR com HTAB aquecida (26/12/2026)

- A regressão executa a instrução guest MTSR para alterar Ks no registrador de segmento ativo, sem editar diretamente o campo pelo host.
- Com PTEs primário e secundário em PP=01, ativar Ks permite leitura e bloqueia escrita nos dois mapeamentos; limpar Ks restaura a escrita.
- O guest também programa Kp via MTSR enquanto supervisor; ao entrar em problem state, Kp=1 permite leitura e bloqueia escrita nos dois mapeamentos, enquanto Kp=0 restaura escrita.
- As traduções são aquecidas antes das mudanças; o teste valida a reavaliação de permissões usando as entradas existentes no cache HTAB.
- Teste-fonte publicado. Compilação, execução, CI e boot de jogos não foram confirmados.


## Xenon — troca guest de VSID via MTSR e seleção de PTE (26/12/2026)

- Adiciona um segundo mapeamento HTAB para o mesmo endereço efetivo, associado a um VSID diferente e a outro frame físico.
- Executa MTSR guest para trocar o VSID do segmento; a leitura do mesmo endereço efetivo deve retornar os bytes do frame alternativo e incrementar a contagem de caminhadas HTAB.
- Executa MTSR novamente para restaurar o VSID original; a leitura deve retornar os dados do mapeamento original, também exigindo nova caminhada em vez de reutilizar uma entrada de cache de outro VSID.
- Teste-fonte publicado; compilação, execução, CI e boot de jogos ainda não foram confirmados.


## MMU — validação de BATs sobrepostas ao restaurar snapshots (26/12/2026)

- `restore_snapshot_checked` agora valida os intervalos efetivos de todas as BATs ativas no snapshot, além de validar tamanho, alinhamento, overflow e permissões.
- Uma BAT só é aceita se não se sobrepuser a nenhuma BAT ativa anterior; janelas adjacentes continuam válidas.
- A validação ocorre antes da troca do estado vivo. Regressão cria um snapshot com duas BATs sobrepostas, tenta restaurá-lo sobre outro AddressSpace já mapeado e verifica que a restauração falha sem perder a tradução anterior.
- Código e teste-fonte publicados; compilação, execução dos testes, CI e boot de jogos ainda não foram confirmados.


### Complemento — MTSRIN guest e seleção de segmento por RB

- Adiciona regressão com instrução MTSRIN real: RB contém `0x10000000`, selecionando SR1, e RT fornece o VSID alternativo.
- Confirma que o mesmo endereço efetivo passa a ler o frame do VSID alternativo e que a contagem HTAB aumenta; em seguida, MTSRIN restaura o VSID original e a leitura retorna ao frame original após nova caminhada.
- É cobertura de código-fonte; não representa compilação, execução validada, CI ou compatibilidade de jogos.


### MTSRIN — proteção de privilégio

- Acrescenta regressão em problem state: MTSRIN deve entregar ProgramException no vetor `0x700` e não alterar o registrador de segmento selecionado.
- Complementa os testes de seleção de VSID via MTSRIN em supervisor state e confirma a proteção de acesso privilegiado no caminho de instrução.
- Teste-fonte adicionado; ainda sem compilação ou execução confirmada.


## MMU — permissões físicas dinâmicas através de BAT (26/12/2026)

- Adicionada regressão que aquece uma tradução BAT com permissões virtuais RWX e altera, em seguida, as permissões da página física de destino.
- O teste exige que leitura continue permitida quando a página física passa a somente leitura, enquanto escrita e execução são negadas.
- Ao alterar a página física para PAGE_NOACCESS, até a leitura deve ser negada, sem precisar reprogramar a BAT.
- O cenário valida a checagem de permissões do backing físico em cada acesso pela rota BAT. Teste-fonte publicado; compilação, execução, CI e boot de jogos não confirmados.


### MFSRIN — varredura de seletores e preservação de destino

- Varre os 16 valores possíveis de `RB[0:3]` e verifica a leitura do SR correspondente por MFSRIN.
- Adiciona caso de alias `RT == RB`: o índice de segmento é consumido antes de o valor do SR substituir o registrador GPR compartilhado.
- Fortalece a exceção de privilégio em problem state: vetor `0x700`, `exception_pending` e preservação de um valor sentinela no GPR de destino.
- Testes adicionados ao código-fonte; compilação, execução local/CI e compatibilidade de jogos permanecem não confirmadas.


### Banco completo de registradores de segmento — MFSR/MTSR/MFSRIN/MTSRIN

- Amplia MTSRIN para percorrer os 16 seletores SR0–SR15 e confirmar que cada escrita alcança o registrador selecionado por `RB[0:3]`.
- Inclui alias `RT == RB` em MTSRIN para verificar que o índice é lido antes da escrita do registrador de segmento.
- Amplia MFSR/MTSR diretos para percorrer os 16 valores do campo SR da instrução, validando escrita e leitura em cada posição.
- MFSRIN já possui varredura completa e caso `RT == RB`; os testes anteriores de privilégio permanecem em vigor.
- Tudo isso é cobertura adicionada ao código-fonte. Não há confirmação de compilação, execução dos testes, CI ou boot de jogos.


### MTSRIN dentro do handler de exceção + retorno por RFI

- Adiciona um fluxo integrado de falha de busca por instrução causada pelo bit N do SR8.
- O handler executa MTSRIN, com RB apontando para o segmento 8, limpa N e em seguida executa RFI.
- Verifica entrada no vetor de instrução, atualização do SR8, restauração de PC/MSR via RFI e retomada da busca da instrução guest.
- O caso complementa o handler anterior baseado em MTSR direto. É teste-fonte; não há compilação, execução ou CI confirmadas.


### Restauração explícita de SR temporário no handler MTSRIN

- Expande o handler integrado de exceção: MTSRIN corrige SR8 para permitir a retomada, altera SR9 temporariamente usando o seletor RB e restaura SR9 a partir de um GPR salvo antes de RFI.
- Verifica cada etapa do handler, o valor restaurado de SR9, a manutenção da correção de SR8, a restauração de PC/MSR e a retomada do guest.
- O teste evita restaurar o bit N do segmento que contém o endereço de retorno, o que causaria uma nova falha de busca. É cobertura de fonte; compilação, execução e CI não foram confirmadas.


### Troca temporária de VSID no handler e restauração antes de RFI

- Adiciona um fluxo com AddressSpaceMemoryBus/HTAB em que o handler instala temporariamente um VSID alternativo por MTSR, confirma que o mesmo endereço efetivo resolve para o frame alternativo, restaura o VSID interrompido e executa RFI.
- Após RFI, o teste verifica PC/MSR, limpeza do marcador de exceção e leitura do frame original do guest, evitando reutilização incorreta do mapeamento usado pelo handler.
- A cobertura é executada por instruções individuais com callbacks de memória; não equivale a um boot completo nem a execução de código comercial. Teste-fonte ainda sem compilação/execução/CI confirmadas.


### Exceção Ks/PP em VSID alternativo e retry após RFI

- O teste HTAB cria um mapeamento alternativo com PP=01, instala-o no SR1 com a chave de supervisor Ks ativa e executa STW no mesmo endereço efetivo.
- A escrita deve falhar com exceção de armazenamento de dados, DAR igual ao endereço efetivo e SRR0 igual ao PC da instrução que falhou; o frame alternativo permanece inalterado.
- O handler restaura o VSID original por MTSR, executa RFI e repete a instrução guest. A repetição deve escrever no frame original, sem modificar o frame alternativo.
- É um teste de instruções guest + AddressSpaceMemoryBus/HTAB; não representa boot de jogo. Código-fonte ainda sem compilação, execução ou CI confirmadas.
