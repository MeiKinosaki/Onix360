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

Não converter testes sintéticos em alegações de boot comercial. Não declarar porcentagem ou versão maior sem marco funcional novo e evidência. Nenhum teste deve depender de ROM/jogo comercial distribuído pelo repositório.

## Estado auditado em 08/12/2026

- Branch principal: `main`.
- Versão formal mantida: `v1.0.41b`; esta atualização de CI não promove versão.
- Execução GitHub Actions #48116579492, commit `c5fbcd89e8a05d01de376eef679ff4102cf2afb9`.
- Windows x64: configuração e build aprovadas; diagnóstico de integração Xenon aprovado; 65 testes aprovados, com 1 teste OpenGL 4.6 ignorado pelo ambiente; ZIP portátil criado e enviado.
- Ubuntu: build e etapa de testes concluídas com sucesso. O job não executa empacotamento Windows.
- Artefato Windows: `Onix360-Windows-x64-Portable`, ID `16192729555`, tamanho 990.081 bytes, SHA-256 `9997e4aea5a513b3b76829fb25bbaa644e3f9101924f0365f776ff570b5aca75`.
- A CI comprova somente build, testes automatizados e empacotamento no commit indicado. Não comprova execução ou gameplay de jogos comerciais.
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
- [ ] Testes de jogos comerciais reais, registrados título a título e sem generalizar resultados.
- [ ] Testes de sessão longa, troca de jogos, salvar/carregar e recuperação de falhas.
- [ ] Benchmarks de CPU/GPU/RAM e compatibilidade por versão/região.
- [ ] Validar ZIP portátil final em instalação limpa do Windows x64.

**Aceitação:** artefato portátil instalado e executado em ambiente limpo; relatório de testes; matriz pública de compatibilidade com evidências.

## Bloqueios conhecidos que impedem declarar 100%

- A ISA PowerPC/FPU/VMX128 ainda não possui cobertura completa demonstrada.
- A execução de jogos comerciais não está comprovada.
- Imports e APIs do kernel permanecem incompletos; metadados cadastrados não equivalem a handlers funcionais.
- GPU Xenos e backends gráficos ainda são parciais.
- Áudio, dispositivos e integração de entrada em jogo precisam de validação real.
- Save States ainda não abrangem todos os subsistemas.
- Diversas configurações de UI ainda não estão ligadas a backends.
- Estabilidade e desempenho em máquina real de 4 GB ainda precisam de medições.
- A CI verde confirma build/testes automatizados no commit testado, não os itens acima.

## Política de promoção

Manter a versão atual até existir um incremento funcional identificado, implementado, coberto por testes e validado pela CI. O progresso global só deve subir quando a evidência justificar o avanço. O PR #1 já foi integrado em 08/12/2026. Não declarar compatibilidade comercial sem evidência por título.
