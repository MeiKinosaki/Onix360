# Onix360 — Livro de engenharia e prevenção de retrabalho

Última auditoria: 08/12/2026  
Branch: `main`  
Versão formal: `v1.0.41b` (não promovida nesta auditoria)

Este documento é o ponto de controle obrigatório antes de qualquer nova implementação. A matriz de 67 critérios continua sendo a referência de aceitação formal. Este livro registra o que já existe, o que foi verificado, o que falhou e o que ainda não pode ser declarado concluído.

## Regras obrigatórias para todo o projeto

1. **Pesquisar antes de codificar.** Verificar árvore do repositório, símbolos, implementações, testes, histórico de commits e issues/PRs pertinentes. Pesquisar nomes alternativos, opcodes, exports e nomes de serviço.
2. **Não reimplementar funcionalidade existente.** Se já existir, ampliar a cobertura, corrigir uma falha demonstrada ou integrar o componente existente. Não criar uma segunda função/classe com a mesma responsabilidade.
3. **Verificar cobertura real dos testes.** Procurar casos positivos, negativos, limites, falhas e efeitos colaterais. Um teste com nome parecido não prova cobertura do comportamento exato.
4. **Especificar antes de alterar.** Identificar contrato, ABI, formato, endianness, alinhamento, estado, exceções, compatibilidade e referência independente.
5. **Uma alteração por vez, com escopo delimitado.** Evitar commits sobrepostos e alterações concorrentes no mesmo arquivo. Buscar SHA atual imediatamente antes de atualizar.
6. **Executar a CI e ler os logs.** Build verde não equivale a testes verdes; testes sintéticos não equivalem a boot de jogo. Se falhar, corrigir a causa, não mascarar o teste.
7. **Registrar o resultado.** Commit, arquivos, testes, workflow/run, jobs, ambiente, evidências, limitações e estado. Nunca afirmar que um trabalho foi validado sem resultado verificável.
8. **Não inflar versão ou porcentagem.** Manter versão até existir incremento funcional novo, validado e documentado. Não calcular progresso global pela quantidade de commits/arquivos/testes.
9. **Não apagar nem duplicar trabalho anterior.** Antes de reverter, identificar o commit-base e comparar os arquivos afetados. Reversão deve ser limitada e registrada.
10. **Aplicar este processo a todos os subsistemas**, não apenas CPU/GPU: loader XEX, kernel, memória, mídia, áudio, entrada, save states, UI, desempenho, integração e distribuição.

## Auditoria de deduplicação — snapshot verificado

A auditoria abaixo é uma verificação de símbolos, arquivos, testes e histórico recente. Não representa revisão linha a linha de todo o repositório nem aceitação formal de subsistema.

| Área | Implementação existente identificada | Testes/artefatos existentes | Diretriz para o próximo trabalho |
|---|---|---|---|
| CPU Xenon / PowerPC | Interpretador em `include/onix360/cpu/powerpc_interpreter.hpp`; estado em `xenon_state.hpp`; VMX em `vmx.hpp` | `powerpc_interpreter_tests.cpp`, `powerpc_exception_delivery_tests.cpp`, `vmx_tests.cpp` | Consultar tabela de opcodes e casos já testados antes de implementar instrução. Não reapresentar LFS/LFD/STFS/STFD como novos. |
| FPU | Os grupos D-form de memória e operações FPU já estão presentes no interpretador; testes existentes incluem LFS, LFD e STFD | Testes de memória FPU e entrega de exceção | Não duplicar. Completar semântica que faltar (FPSCR, arredondamento, exceções IEEE etc.) apenas após localizar exatamente os casos existentes e comparar com referência independente. |
| XEX | Loader, header, mapper PE, imports, normal blocks, security/import handling e descompressão LZX existem | Testes específicos de header, loader, mapper, imports, LZX, synthetic boot e security imports | Não criar outro parser/mapper. Procurar lacunas no caminho real de inicialização, dependências e ABI dos imports. |
| Kernel / memória virtual | Runtime, heap, AddressSpace e exports existem; MEM_COMMIT, MEM_DECOMMIT, NtProtectVirtualMemory e NtQueryVirtualMemory têm código e testes | `nt_allocate_virtual_memory_tests.cpp`, `address_space_tests.cpp`, `kernel_runtime_tests.cpp` e metadados de exports | Não repetir essas APIs. Conferir os contratos e estados já cobertos antes de adicionar outro export. |
| GPU Xenos | Decoder ALU de 96 bits, tradutor ALU vetorial, fetch decoder, control flow, shader IR, command processor e framebuffer existem | `xenos_command_processor_tests.cpp`, `xenos_framebuffer_tests.cpp` e testes associados no repositório | O tradutor vetorial explicitamente rejeita efeitos escalares e scalar write mask. ALU escalar é uma lacuna candidata; antes de codificar, validar codificação/opcodes e semântica com fonte independente. |
| Discos / content | ISO, SVOD/GDF, STFS, filesystem guest e bibliotecas de conteúdo existem | Testes ISO, SVOD/GDF, STFS, guest filesystem e content library | Não duplicar leitores de formato. Auditar fragmentação, casos corrompidos, leitura sob demanda e integração guest. |
| Áudio / entrada | Audio engine, Windows PCM, XInput, controller state/mapping e XAM input service existem | Testes de áudio, PCM, controller state/mapping e XAM | Não confundir backend de host com integração funcional no guest. |
| Save states | State file e slots existem | `state_file_tests.cpp`, `state_slots_tests.cpp`, testes de save state Xenon | Não declarar save state completo sem serializar todos os subsistemas e testar fechar/reabrir processo. |
| UI / biblioteca | Aurora window, settings, favorites, game profiles, cover library/downloader e game library existem | Testes de UI state, settings, favorites, profiles, covers e game library | Não criar telas duplicadas. Verificar se cada ação está conectada ao backend e persistida. |
| Desempenho / backends | Performance controller e backends D3D11/D3D12/OpenGL/Vulkan existem | Testes por backend e performance controller | Existência de backend/opção não comprova integração ou desempenho no Intel UHD/4 GB. Medir antes/depois. |

## Registro de correção — tentativa duplicada de FPU (08/12/2026)

A tentativa recente de adicionar LFS/LFD/STFS/STFD foi redundante: a revisão do commit anterior mostrou que a implementação e testes FPU já existiam antes dessa tentativa. A CI dos commits da tentativa falhou em `powerpc_interpreter_tests`, com falhas nos casos LFD e no caso de store com atualização.

Para não manter código duplicado ou testes defeituosos:
- `include/onix360/cpu/powerpc_interpreter.hpp` foi restaurado para o conteúdo existente no commit `13ef2f6886aeac41c9f1064a4655fb0230e44611`.
- `tests/powerpc_interpreter_tests.cpp` foi restaurado para o mesmo commit-base.
- Reversões publicadas: `73e6770024af6185a9357cd1f06c39e6e6930f36` e `44c63c687e09d1c4212de56272a0b7152fa39514`.
- A CI das reversões foi disparada; os resultados precisam ser consultados antes de declarar a árvore estável.
- A funcionalidade FPU anterior foi preservada. Nenhuma nova capacidade FPU é reivindicada por esta tentativa.

## Estado de validação das alterações recentes

| Alteração | Evidência | Resultado verificado |
|---|---|---|
| Relatar páginas reservadas em `NtQueryVirtualMemory` | Commit `ceb6114e57e17b404bda8d8b85ac05f5f3d812f5`; workflow [48144441142](https://github.com/MeiKinosaki/Onix360/actions/runs/48144441142) | CI concluída com sucesso |
| Teste para página descomprometida/reservada | Commit `13ef2f6886aeac41c9f1064a4655fb0230e44611`; workflow [48144478494](https://github.com/MeiKinosaki/Onix360/actions/runs/48144478494) | CI concluída com sucesso |
| Tentativa duplicada FPU | Commits `e3425c6`, `58ad011`, `d91dfdb`, `e0a2d6d`; workflows [48144980644](https://github.com/MeiKinosaki/Onix360/actions/runs/48144980644), [48145430763](https://github.com/MeiKinosaki/Onix360/actions/runs/48145430763), [48145592669](https://github.com/MeiKinosaki/Onix360/actions/runs/48145592669), [48152269927](https://github.com/MeiKinosaki/Onix360/actions/runs/48152269927) | CI falhou nos testes PowerPC; código e testes redundantes foram revertidos |
| Reversão da tentativa FPU | Commits `73e6770024af6185a9357cd1f06c39e6e6930f36` e `44c63c687e09d1c4212de56272a0b7152fa39514`; workflows [48152794557](https://github.com/MeiKinosaki/Onix360/actions/runs/48152794557) e [48152847802](https://github.com/MeiKinosaki/Onix360/actions/runs/48152847802) | Pendente no momento desta edição; consultar resultado antes de prosseguir com alteração na mesma área |

## Próxima lacuna candidata — ALU escalar Xenos

O decoder `XenosMicrocodeFetchDecoder::decode_alu` já extrai `scalar_opcode`, `scalar_destination`, `scalar_write_mask` e `scalar_clamp`. O tradutor `translate_vector_alu` rejeita explicitamente `scalar_write_mask != 0`. Portanto, a próxima frente candidata é semântica escalar, não reimplementar decoder, ALU vetorial ou fluxo de controle.

Antes de implementar:
- conferir a definição dos campos de ALU e cada opcode escalar em documentação/referência independente;
- conferir a representação de registradores escalares e vetoriais no shader IR/runtime;
- identificar exatamente os opcodes já aceitos ou executados por outro caminho;
- escolher um subconjunto fechado, com operandos temporários/constantes, máscaras e efeitos colaterais definidos;
- adicionar testes de decode, tradução, execução, rejeição de operandos não suportados e comparação com vetores de referência;
- não conectar ao renderer como funcional até provar o caminho completo.

Nenhum opcode escalar é declarado implementado neste registro.

## Métricas formais preservadas

- Critérios formais aceitos: **0/67**, até que os gates da matriz sejam satisfeitos.
- Percentual global de código: **não mensurado**.
- Jogos comerciais com boot/gameplay comprovado: **0**.
- Versão: **v1.0.41b**.

A contagem formal não apaga código parcial existente. Da mesma forma, código parcial, build e testes unitários não são promovidos artificialmente a compatibilidade comercial.


## Auditoria de limpeza e correção de teste órfão (09/12/2026)

- Snapshot da árvore `main`: 171 arquivos versionados, incluindo 68 arquivos `.cpp` em `tests/` e 3 arquivos em `src/`. Esses números descrevem a árvore, não a quantidade de componentes úteis ou funcionalidades concluídas.
- A comparação entre os 68 testes e os registros do `CMakeLists.txt` encontrou um teste existente não incluído no CTest: `tests/slot_navigation_tests.cpp`. O teste cobre movimentação esquerda/direita/cima/baixo nos dez slots e limites inválidos.
- Correção: registrado `onix360_slot_navigation_tests` no CMake/CTest, sem criar outro teste e sem remover código. Commit: `ea70a641daa9866ca0e3e6f9d9863efea42a7f63`.
- A execução CI `48378335660` corresponde ao commit anterior `d48cb0bebef16849ca5e59e575d0ec0ec6c474e8`; Ubuntu concluiu build/teste com sucesso, Windows ainda estava em andamento na consulta. Essa CI não valida a correção do teste órfão, pois foi iniciada antes do commit acima.
- Auditoria do microcódigo: `translate_scalar_alu()` existe e possui teste direto, mas a busca no arquivo não encontrou chamada pelo pipeline de tradução principal. Portanto, permanece classificada como função isolada/não integrada; não deve ser tratada como tradução escalar nativa executável pelo caminho normal.
- Nenhum arquivo foi apagado nesta etapa. Não há base suficiente para classificar arquivos inteiros como inúteis apenas pela árvore ou por ausência de referência textual simples. Próxima limpeza deve usar análise de referências cruzadas e dependências por componente, seguida de build e CTest em Windows e Linux.


## Auditoria de referências cruzadas — etapa 2 (09/12/2026)

- Revisada a árvore de headers e as relações diretas de `#include` dos subsistemas GPU, CPU, kernel, memória, storage, XEX, áudio, input, UI, state e machine, além dos includes dos 68 testes e dos três arquivos em `src/`.
- Único header de produção sem referência direta identificada no inventário de includes: `include/onix360/library/http_cover_downloader.hpp`. A classe `HttpCoverDownloader` não é chamada pela UI nem por outro componente, e `CMakeLists.txt` não vincula `winhttp`. É código dormente/não integrado, não uma funcionalidade comprovada. Foi preservado porque download automático de capas é requisito funcional do Onix360; removê-lo eliminaria uma capacidade planejada em vez de limpar duplicação. Deve ser integrado com testes ou removido numa decisão futura, sem alegar que funciona hoje.
- Revisão CMake: os 68 arquivos de teste em `tests/*.cpp` possuem alvo `add_executable` e registro `add_test`; o teste de navegação órfão foi corrigido no commit `ea70a641`. Os três arquivos em `src/*.cpp` estão listados no build principal. `tools/onix360_test_runner.cpp` e `tools/onix360_xex_probe.cpp` possuem alvos próprios.
- Não foi comprovada duplicação de arquivos ou classes entre os subsistemas examinados. Nenhum arquivo de produção foi removido, pois não há prova segura de que os candidatos não atendam a requisitos existentes.
- A função `translate_scalar_alu()` continua marcada como código experimental isolado: é exercitada diretamente pelo teste, mas não foi localizada no fluxo principal. Não foi removida nem declarada integrada.
- CI `48379151753` para o commit `ea70a641`: build e testes concluídos com sucesso em Windows e Ubuntu. CI `48379203715` para `f0a12571`: build e testes concluídos com sucesso nos dois sistemas; workflow ainda estava finalizando etapas posteriores. CI `48379527394` para o commit atual `837a81d5`: Ubuntu concluiu build/testes; Windows ainda estava no build na última consulta.


## Limpeza de nomenclatura legada da janela (09/12/2026)

- A classe principal da janela estava nomeada `PCSX2Window`, apesar de pertencer ao Onix360. A referência em `src/main.cpp` confirmava que não era código morto; era nomenclatura herdada e enganosa.
- Renomeada para `Onix360Window` em `include/onix360/ui/aurora_window.hpp` (commit `483acee21162132fa31d2e4c2e5822afdadbff35`) e atualizada a instanciação em `src/main.cpp` (commit `e0959fde0b4ba1bf065d7f1f3679e6948b455c86`). A releitura dos dois arquivos confirmou o novo símbolo e ausência do antigo nesses pontos.
- Nenhum método ou comportamento da janela foi alterado; não houve remoção de código.
- CI do header rename `48380783842` e do update de main `48380869099` estavam pendentes na consulta; não declarar a alteração compilada/testada até ambos concluírem.
- A pesquisa de módulos GPU também identificou `XenosTexture` e `XenosVertexPipeline` como código sem integração de alto nível demonstrada; foram preservados por serem capacidades centrais necessárias, não lixo descartável.


## Deduplicação da conversão IEEE-754 binary16 (10/12/2026)

- Auditoria interna dos módulos GPU encontrou duas implementações independentes de half-float: uma em `xenos_texture.hpp` e outra em `xenos_vertex_pipeline.hpp`.
- A versão do pipeline de vértices normalizava subnormais com expoente incorreto: usava `127 - 15 - shift`, enquanto a normalização correta começa no expoente não enviesado -14 e decrementa a cada deslocamento. Isso alterava os valores de subnormais.
- Criado `include/onix360/gpu/xenos_half_float.hpp` com uma única conversão compartilhada para binary16→binary32, incluindo zero com sinal, subnormais, números normais, infinitos e NaNs.
- Os dois módulos preservam seus métodos internos como wrappers para a função comum; as implementações duplicadas foram removidas. Commits: helper `85eaf83a2cef007ddc9716ce1227641a7b722f25`, textura `f86b3b982118b1bdaf763b6547ac3311ffed21a2`, vértices `df36b669f0c5f015f6b54fdc4cc1d99b5cfc8bcc`.
- Criado `tests/xenos_half_float_tests.cpp` com casos de zero positivo/negativo, 1.0, -2.0, menor subnormal, maior subnormal, ±infinito e NaN; registrado no CTest via CMake. Commits: teste `9ae0c5cefb0409e69fc1dce574b6cb7f6ded49d9`, CMake `17f65502ebbd3a277a178b6212bf73250dc4d9a7`.
- Releitura pós-commit confirmou que ambos os módulos agora chamam `detail::half_to_float` e não contêm mais os corpos duplicados.
- CI dos commits de helper/textura/vértices: runs `48381612990`, `48381706650` e `48388951548` concluídos com sucesso em Windows e Ubuntu. Para o commit do novo teste `9ae0c5c`, Ubuntu passou e Windows ainda estava em andamento; CI do registro CMake `17f6550` estava na fila na última consulta. Portanto, o novo teste ainda não está declarado validado nos dois sistemas.
- Escopo: deduplicação e correção numérica local. Não implica integração do pipeline de vértices/texturas ao renderer nem compatibilidade de jogos.


## Deduplicação do tamanho dos formatos de vértice Xenos (10/12/2026)

- Auditoria identificou dois switches independentes que mapeavam `VertexElementFormat` para tamanho em bytes: `XenosVertexPipeline::element_size` e `XenosCommandProcessor::vertex_element_byte_size`.
- Criada a função canônica `onix360::gpu::vertex_element_byte_size` no cabeçalho `xenos_vertex_pipeline.hpp`. A validação do layout usa essa função via wrapper interno e o command processor também encaminha para ela; as duas tabelas duplicadas foram removidas.
- Adicionados 20 `static_assert` em `tests/xenos_command_processor_tests.cpp`, cobrindo todos os 20 formatos, sem criar arquivo de teste adicional.
- Commits: função compartilhada `36d754b7623cfe071723453f467768f47984e95a`; command processor `bb66c0f21fb137a71bfd23e16cc655569fc6b3c4`; asserts `0586dc64eecca09f865b8208a50b276cfc5099f1`.
- Releitura dos arquivos confirmou que o command processor encaminha para a função canônica e que os 20 asserts estão no teste existente.
- CI dos três commits estava pendente/em andamento na última consulta (runs `48475193871`, `48475240286`, `48475318190`). Portanto, a mudança ainda não está declarada compilada/testada.
- Não houve alteração de decodificação de formatos nem de layout binário. A versão do projeto permanece inalterada.


## Consolidação da conversão endian Xenos no command processor (10/12/2026)

- O helper compartilhado `include/onix360/gpu/xenos_endian.hpp` agora é usado pelos três caminhos identificados: fetch de vértices, leitura de memória em `WAIT_REG_MEM` e decodificação de índices DMA em `DRAW_INDX_2` (índices de 16 e 32 bits).
- Foram removidos do command processor os dois switches e a lambda duplicados. Os caminhos agora verificam o retorno do helper; erro de modo resulta em falha explícita, sem aceitar silenciosamente conversão inválida.
- Adicionados cinco `static_assert` no teste existente `tests/xenos_command_processor_tests.cpp`, cobrindo modos 0, 1, 2, 3 e rejeição do modo 4. Nenhum novo arquivo de teste foi criado.
- Commits: integração no command processor `8e1466e910eaa74545bd641305799cd12c1b084f`; cobertura compile-time `af4bd69265abc160c4ef76107f1fcce72b6d968e`.
- Releitura pós-commit confirmou o include compartilhado, três pontos de uso no command processor e ausência dos switches/lambda duplicados; os asserts estão no teste já registrado no CMake.
- Status de compilação e execução: aguardando a CI disparada para os commits acima. Não declarar validado até Windows e Ubuntu concluírem build e testes.
- Escopo: deduplicação da transformação endian e cobertura compile-time. Não comprova, por si só, precisão completa do subsistema GPU nem compatibilidade com jogos comerciais.


## Integração da ALU escalar no fluxo de tradução de slots Xenos (10/12/2026)

- Auditoria confirmou que `translate_scalar_alu()` e o executor escalar já existiam, mas só eram exercitados diretamente pelo teste unitário; o tradutor de fluxo e a entrada do command processor usavam exclusivamente a tradução vetorial.
- Adicionado `XenosMicrocodeFetchDecoder::translate_alu_stream()`: percorre slots nativos de 96 bits, traduz a metade vetorial quando presente, traduz a metade escalar quando presente e preserva ambas no mesmo `XenosShaderProgram::Instruction` para operações co-emitidas.
- O caminho escalar permanece deliberadamente limitado aos opcodes/operandos que `translate_scalar_alu()` já resolve sem constantes, predicação ou endereçamento relativo. Slots escalares não suportados são rejeitados; não são descartados silenciosamente. Controle de fluxo nativo continua fora do escopo.
- `XenosCommandProcessor::load_native_vertex_alu_program()` foi ligado ao tradutor completo `translate_alu_stream()`, substituindo a chamada anterior ao tradutor exclusivamente vetorial.
- O teste existente `tests/xenos_microcode_scalar_tests.cpp` agora cobre tradução de slot escalar completo, execução no shader IR, co-emissão vetorial+escalar e rejeição de opcode escalar de dois operandos ainda não resolvido. Não foi criado arquivo de teste redundante.
- Commits: tradutor `d0d5e74c8d238fd3d1e7db6512f4447a668e6706`; ligação ao command processor `9c1ed774e42c9f31f1e967e9c020f58acc36dca8`; testes `e3d3889b66828764afbdc696d614819d197c98f9`.
- Releitura confirmou a presença do tradutor completo e que a entrada `load_native_vertex_alu_program()` o utiliza. A execução de shader IR já existente aplica a operação escalar e a vetorial no mesmo passo.
- CI dos três commits ainda estava em andamento na consulta: runs `48509690572`, `48509726275` e `48509755295`; Ubuntu estava em build/configure e Windows ainda em configure/fila. Portanto, build/teste desta integração ainda não estão validados.
- Escopo não inclui tradução de todos os opcodes escalares, resolução de constant banks, predicação nativa, endereçamento relativo, exports, controle de fluxo completo, pixel shader nativo nem compatibilidade de jogos. Não aceitar critério amplo de GPU com base nesta etapa.


## Regressão integrada — bits R/C da HTAB no caminho CPU–memória

- **Commit de teste:** `71f2844b9902d5f06feaf2ab7b4e9787cd26ce51`.
- **Arquivo:** `tests/powerpc_interpreter_tests.cpp`.
- **Cobertura adicionada:** após um fetch de instrução através de `AddressSpaceMemoryBus` e da HTAB, o teste consulta PTE1 e exige R=1/C=0; após uma escrita de dados na mesma tradução, exige R=1/C=1.
- **Objetivo:** proteger a integração entre tradução por VSID/PTE, permissões físicas e atualização dos bits de referência/alteração, sem confundir fetch com escrita.
- **Estado:** regressões adicionadas ao código-fonte; compilação e execução ainda não validadas nesta etapa. Nenhum critério formal é aceito por esta alteração.
- **Limite:** fixture sintética de memória; não demonstra precisão temporal, cobertura completa da MMU Xenon ou compatibilidade com jogos.


## Exceção de armazenamento para falha de tradução HTAB (22/12/2026)

- **Commit:** `1eafe8b68a10bb9f3c3d00127e8155e8166cc374`.
- **Arquivo:** `tests/powerpc_exception_delivery_tests.cpp`.
- **Cobertura:** uma leitura LWZ com VSID válido, HTAB configurada e PTE ausente deve retornar `MemoryFault`, entrar no vetor de data-storage `0x300`, salvar o PC da instrução em SRR0 e registrar o endereço efetivo original em DAR.
- **Limite:** teste sintético da integração entre walker HTAB, callback de memória e wrapper de exceções; não prova conformidade integral do MMU PowerPC nem execução de jogos.
- **Validação:** teste adicionado e relido no repositório; compilação e execução ainda não confirmadas.


## Transferências HTAB entre frames físicos não contíguos (23/12/2026)

- **Commits:** implementação `3f339507bf520feebb0857be7d78becaf02ed4bf`; regressões `4212c7126cfa75a1829f1f5f66ff406c8a10bb38`.
- **Implementação:** callbacks de leitura, escrita e fetch passam a dividir acessos HTAB nos limites de páginas virtuais e traduzir cada fragmento separadamente. O caminho de tradução simples, que devolve um único endereço físico, continua exigindo contiguidade.
- **Proteção contra stores parciais por falta de mapeamento/permissão:** a faixa inteira é pré-validada antes da cópia; só depois os fragmentos físicos são transferidos. Isso não promete atomicidade contra mutações concorrentes da HTAB ou falhas externas durante a segunda passagem.
- **Testes adicionados:** leitura e escrita atravessando duas páginas virtuais adjacentes que apontam para frames físicos não contíguos; store com segunda PTE ausente deve falhar sem alterar o primeiro frame.
- **Validação:** código e testes gravados e commits retornados pelo GitHub. Build, execução dos testes e CI ainda não confirmados. Nenhum critério formal aceito por esta etapa.
- **Limite:** fixture sintética do walker HTAB; não demonstra precisão integral da MMU Xenon nem compatibilidade com jogos.


## Proteção da segunda página em stores HTAB (23/12/2026)

- **Commit de regressão:** `e76f0ad4690752d46abab86280d8d46b50cc133d`.
- **Caso coberto:** uma escrita que começa em uma página PP=10, permitida para Kp, e atravessa para uma página PP=11, negada para Kp em problem state.
- **Resultado esperado no teste:** callback rejeita a escrita durante a pré-validação e os bytes sentinela do primeiro frame permanecem inalterados.
- **Validação:** teste adicionado e relido no repositório; compilação, execução e CI ainda não confirmadas.
- **Escopo:** regressão sintética de proteção por PTE; não comprova todas as combinações arquiteturais de Ks/Kp/PP nem a MMU completa do Xenon.


## Regressão da matriz de permissões PTE Ks/Kp/PP (23/12/2026)

- Commit de teste: `22b03ec5d33e5ca4e292990b8c63cc25081329a4`.
- Acrescentada cobertura exaustiva do helper `AddressSpaceMemoryBus::pte_allows_access`: ambos os estados de chave (sem chave selecionada / chave selecionada), PP=00/01/10/11 e Read/Write/Execute, além de rejeição de PP reservado.
- Contrato exercitado conforme o código atual: sem chave, PP=00/01/10 permitem escrita e PP=11 nega escrita; com chave, PP=00 nega tudo, PP=01 e PP=11 permitem leitura/execução mas negam escrita, PP=10 permite os três acessos. Execute usa a mesma regra PP de Read; o bit N do segmento é uma verificação separada no tradutor.
- Limite da cobertura: o novo bloco testa diretamente a tabela de permissões PTE. Não substitui testes integrados da seleção real de Ks/Kp via MSR[PR], nem prova a entrega arquitetural de exceções para todos os acessos.
- Estado: teste adicionado; compilação, execução local/cloud e CI ainda não confirmadas. Nenhum gate da MMU é promovido a aprovado.


## Regressão integrada da seleção Ks/Kp pelo MSR[PR] (23/12/2026)

- **Commit de teste:** `2819d3cb6b92eae586809c37e50ba8f34beff012`.
- **Cobertura:** percorre MSR[PR]=0/1, as chaves Ks/Kp no registrador de segmento e PP=00/01/10/11, exercitando callbacks reais de leitura, escrita e fetch através de `AddressSpaceMemoryBus` e HTAB.
- **Oráculo:** a chave efetiva é Ks em supervisor (PR=0) e Kp em problem state (PR=1); a outra chave do SR é selecionada no fixture como controle negativo. As permissões esperadas seguem a tabela já documentada na regressão isolada.
- **Estado:** teste adicionado e commit registrado; ainda não compilado nem executado. Não declarar a seleção arquitetural validada até execução e revisão dos resultados.
