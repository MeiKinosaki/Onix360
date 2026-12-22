# Onix360
## Estado atual — v0.1b (auditoria de progresso: 22/12/2026)

- **Versão oficial atual:** v0.1b.
- **Regra de numeração:** avançar sequencialmente, sem saltos: v0.1b, v0.2b, v0.3b... Uma versão só é promovida depois que o marco correspondente estiver implementado, integrado e validado; commits intermediários e CI pendente não promovem versão.
- **Histórico:** a antiga série v1.0.x foi encerrada e permanece abaixo apenas como registro histórico. A redefinição para v0.1b não apaga código, commits, testes ou marcos anteriores.
- **Índice estimado de implementação:** **34,2%** (estimativa ponderada por subsistema; mede amplitude de implementação parcial, não conclusão funcional nem compatibilidade).
- **Aceitação formal:** **0/67 critérios aceitos**. A matriz de aceitação é cumulativa e exige evidências específicas; não deve ser confundida com o índice estimado de implementação.
- **Compatibilidade com jogos comprovada:** nenhum título com boot ou gameplay confirmado (0 títulos).
- **CI comprovada na main:** PRs #35–#43 integrados em 18/12/2026 após workflows de Windows x64 e Ubuntu aprovados. Isso não valida automaticamente a branch atual.
- **Branch de desenvolvimento:** PR #49, ainda aberto e em rascunho; não há execução CI encontrada para o head atual nesta auditoria.
- **Nota:** código escrito, testes existentes, testes executados, builds e gameplay são métricas distintas. Não declarar jogo funcional sem evidência de boot e execução.

## Desenvolvimento por subsistema

| Subsistema | Peso | Implementação estimada |
|---|---:|---:|
| CPU Xenon / PowerPC / VMX | 15% | 28% |
| Loader XEX e inicialização | 10% | 42% |
| Discos e Content (ISO, STFS, SVOD) | 8% | 30% |
| Kernel Xbox 360 / XAM | 12% | 36% |
| GPU Xenos | 20% | 32% |
| Áudio e entrada | 6% | 30% |
| Save States | 8% | 28% |
| Interface e biblioteca | 6% | 55% |
| Memória e desempenho | 7% | 42% |
| Integração, distribuição e plataformas | 8% | 30% |
| **Índice global ponderado** | **100%** | **34,2%** |

Os valores por subsistema são estimativas de engenharia baseadas no inventário de código e nas lacunas da matriz; serão revisados quando houver auditoria funcional mais profunda. A fórmula é a soma de (peso × estimativa) de cada subsistema. O índice não substitui os 67 critérios de aceitação nem a matriz de compatibilidade.

O plano técnico está em [`docs/SUBSYSTEM_ROADMAP.md`](docs/SUBSYSTEM_ROADMAP.md), e a separação entre implementação, testes, builds e compatibilidade está em [`docs/implementation-validation-matrix.md`](docs/implementation-validation-matrix.md). PS2 permanece fora do escopo.

## Histórico técnico — antiga numeração v1.0.41b


- **Progresso global:** não mensurado de forma confiável. Os percentuais em marcos antigos abaixo são registros históricos de andamento, não métricas atuais, nem percentuais de código ou compatibilidade. Consulte `docs/implementation-validation-matrix.md` para a auditoria atual e os 67 critérios.
- Adicionada `translate_control_flow_with_predicated_transfers` para traduzir `COND_JUMP` e `COND_CALL` com predicado BOOL para desvios IR seguidos de `Jump/Call`; `RETURN` e blocos `EXEC/EXEC_END` suportados permanecem disponíveis.
- Adicionada `GameSession::install_native_vertex_control_flow_with_predicated_transfers_from_guest_memory`, que conecta a tradução à ALU vetorial suportada, carrega BOOL pela memória virtual guest e instala o programa vertex.
- O chamador ainda precisa fornecer destinos resolvidos para cada registro nativo. A conversão entre endereços/sequence nativos e PCs IR, especialmente após inserção dos desvios BOOL, não é automática; esta rota é um tradutor parcial, não decodificação integral do fluxo Xenos.
- Commits: `e25f018216a5c3568bcc02619ec36e51259f9b3c` (tradutor) e `823f1b686c286ad83a1d5b24b46484eafe9365d3` (integração à sessão).
- **Limites:** sem descoberta automática de destinos, sem semântica completa de direção/condição de hardware, sem tradução combinada com loops e ALLOC funcional, e sem acionamento automático a partir dos draws PM4.
- **Validação atualizada após a integração na `main`:** GitHub Actions da `main`, commit `89a49446bee226f9844a2c00cbc26a08866babb2`, execução [#47993644123](https://github.com/MeiKinosaki/Onix360/actions/runs/47993644123) concluída com sucesso. Windows: Configure, Build, diagnóstico direto de integração Xenon, Test, geração e upload do pacote portátil passaram. Ubuntu: Configure, Build e Test passaram; etapas exclusivas do Windows foram ignoradas conforme esperado. Artefato `Onix360-Windows-x64-Portable` gerado (987.839 bytes; SHA-256 `665439a8edcbba497d3a76624d187cf8c3f4b3c7f7135a95614c794a2ba53a9e`). Esta CI valida compilação e testes automatizados, não boot ou gameplay de jogos de Xbox 360; nenhum jogo de Xbox 360 está comprovado em execução.

## Marco v1.0.40b — saltos nativos incondicionais Xenos

- Progresso global registrado: **99%** (índice de andamento; não representa compatibilidade nem conclusão medida).
- Adicionada `translate_control_flow_with_resolved_transfers`, que aceita `COND_JUMP` e `COND_CALL` apenas quando incondicionais e não predicados, com destino IR resolvido externamente; mantém `RETURN` e blocos `EXEC/EXEC_END`.
- Adicionada `GameSession::install_native_vertex_control_flow_with_resolved_transfers_from_guest_memory`, integrando o fluxo, ALU vetorial suportada, constantes BOOL guest e instalação no estágio vertex.
- Alvos são verificados contra o tamanho do IR. A rotina falha em saltos/chamadas condicionais ou predicadas e em instruções ainda não suportadas.
- Commits: `21a238a325443f748a2095d32021c1a559f4cd15` (tradutor) e `b5029f0aa8f46d0093528f6245ecc7dca74432b6` (integração).
- **Limites:** conversão dos endereços nativos para PCs IR continua externa; não há resolução automática de sequência/fetch allocation, nem semântica completa de direção/condição de `COND_JUMP`, chamadas predicadas ou integração automática dos pacotes PM4. A versão não amplia a compatibilidade com jogos comprovada.
- **Validação:** não foram executados testes nem build; CI e pacote portátil atualizado não confirmados. Nenhum jogo de Xbox 360 comprovado em boot ou gameplay.

## Marco v1.0.39b — subrotinas nativas Xenos com destino resolvido

- Progresso global registrado: **99%** (índice de andamento, não compatibilidade).
- Adicionada `translate_control_flow_with_subroutines`: traduz o subconjunto de `COND_CALL` incondicional/não predicado e `RETURN` para `Call/Return` no IR.
- Destinos das chamadas são fornecidos pelo chamador como PCs IR já resolvidos. O tradutor rejeita chamadas condicionais/predicadas e alvos inválidos; não presume a unidade dos endereços nativos.
- Adicionada `GameSession::install_native_vertex_control_flow_with_subroutines_from_guest_memory`, que traduz o fluxo e a ALU vetorial suportada, carrega BOOL guest e instala o programa no estágio vertex.
- Commits: `5c623a32daedebe2f134a6693b055dcf3d9017ec` (tradutor) e `36a9309a7df4f1aa87253819e1ecd27ea883f401` (integração à sessão).
- **Limites:** destinos ainda precisam ser resolvidos externamente; não há construção automática de subrotinas, conversão de endereços CF, pilha de hardware completa, chamadas condicionais, saltos nativos ou integração automática a draws PM4.
- **Validação:** não foram executados testes nem build; CI e pacote portátil atualizado não confirmados. Nenhum jogo de Xbox 360 comprovado em boot ou gameplay.

## Marco v1.0.38b — integração de loops nativos Xenos à sessão

- Progresso global registrado: **98%** (índice de andamento do projeto, não compatibilidade).
- Adicionada `GameSession::install_native_vertex_control_flow_with_loops_from_guest_memory`.
- A sessão agora pode traduzir o subconjunto `EXEC/EXEC_END` + `LOOP_START/LOOP_END`, traduzir a ALU vetorial suportada, carregar constantes BOOL pelo endereço virtual guest e instalar o programa no estágio vertex Xenos.
- A contagem de cada loop permanece um parâmetro explícito resolvido pelo chamador; não foi inventada uma interpretação da tabela nativa de loop constants.
- A instalação só ocorre após as etapas de tradução e leitura BOOL terem sucesso; programas condicionais/calls/jumps mistos continuam rejeitados nesta rota.
- Commits: `96fa96e319dab6e35d0a56977e76f417ffe2280a` (tradutor de loops) e `326fc104df0c70d33381f3c6bf88e303dfeb4c12` (integração à sessão).
- **Limites:** não há descoberta automática das contagens de loop nem da base BOOL; o subconjunto não cobre predicados, chamadas, retornos, saltos, ALLOC funcional ou a semântica completa de endereçamento/sequence do hardware. A tradução ainda não é acionada automaticamente por pacotes PM4 de jogos.
- **Validação:** não foram executados testes nem build; CI e pacote portátil atualizado não confirmados. Nenhum jogo de Xbox 360 comprovado em boot ou gameplay.

## Marco v1.0.37b — tradução estrutural de loops nativos Xenos

- Progresso global registrado: **97%** (índice de andamento do projeto, não compatibilidade).
- Adicionada `translate_control_flow_with_loops`, que pareia `LOOP_START/LOOP_END` por identificador e aninhamento lexical.
- Constrói `LoopBegin/LoopEnd` no IR, valida profundidade máxima de 16, identificadores, contagens não nulas e limite total de instruções.
- As contagens de repetição são fornecidas explicitamente pelo chamador; o tradutor não presume que o bit `repeat` ou outros campos codifiquem diretamente o número de iterações.
- Mantém `COND_EXEC`, chamadas, retornos e saltos condicionais rejeitados nesta rota, evitando achatamento incorreto.
- Commit de código: `96fa96e319dab6e35d0a56977e76f417ffe2280a`.
- **Limites:** ainda não há resolução automática da tabela nativa de constantes de loop, nem integração automática com os pacotes PM4/draw. A interpretação dos endereços/counts EXEC continua parcial.
- **Validação:** não foram executados testes nem build; CI e pacote portátil não confirmados. Nenhum jogo de Xbox 360 comprovado em boot ou gameplay.

## Marco v1.0.36b — tradução nativa inicial de EXEC/COND_EXEC para vertex shader

- Progresso global registrado: **96%** (de 95% para 96%); índice de andamento do projeto, não percentual de compatibilidade.
- Adicionada `translate_control_flow_with_predicates`: decodifica registros nativos e monta blocos `EXEC`/`EXEC_END` e `COND_EXEC`/`COND_EXEC_END`/`COND_EXEC_PRED`/`COND_EXEC_PRED_END` em IR, resolvendo o destino de salto para o fim do bloco protegido.
- Adicionada `GameSession::install_native_vertex_control_flow_from_guest_memory`: traduz o fluxo de controle e a ALU vetorial suportada, carrega BOOL constants da memória virtual guest e instala o resultado no processador Xenos da sessão.
- Corrigida a polaridade dos desvios condicionais: como o ramo IR salta sobre o bloco protegido, ele deve saltar quando a condição nativa não é satisfeita.
- Commits de código: `791ce3c427707a930419bf991a53c5feb1668673` (tradutor), `f8aa040847a0428592f2d223c3b69b508e714050` (integração na sessão), `265b86395e4a798161f744a1c6ef8cf17052263b` (dependência explícita) e `7398e3b2448f58430d0c24d3c2707d13ed1efee6` (correção da polaridade).
- **Limites:** `LOOP_START/END`, `COND_CALL`, `RETURN`, `COND_JUMP`, `ALLOC` com semântica de alocação e `predicate_clean` continuam sem tradução executável; `predicate_clean` é rejeitado. Os campos `address/count` são interpretados como intervalos de slots ALU no subconjunto atual, sem resolver todos os modos/semânticas de endereçamento do hardware. A base BOOL ainda é informada pelo chamador. Não equivale ao microcódigo Xenos completo.
- **Validação:** não foram executados testes nem build nesta rodada; CI e pacote portátil atualizado não confirmados. Nenhum jogo de Xbox 360 comprovado em boot ou gameplay.

## Marco v1.0.35b — instalação de vertex control-flow com BOOL constants da memória guest

- Progresso global registrado: **95%** (de 94% para 95%); índice de andamento do projeto, não percentual de compatibilidade.
- Adicionada `GameSession::install_vertex_control_flow_from_guest_memory`, uma operação de sessão que copia o estado inicial do shader, carrega as constantes BOOL pelo endereço virtual guest (usando a tradução e leitura implementadas anteriormente) e instala o fluxo/ALU IR no `core_.gpu`.
- O banco BOOL carregado passa a fazer parte do estado inicial copiado para o vertex shader que será executado nos draws seguintes pelo Xenos command processor.
- A operação falha sem instalar o programa se a sessão não estiver ativa ou se a leitura/tradução da memória falhar; o setter do processador mantém a validação dos limites de fluxo/ALU e dos registradores de entrada/saída.
- Commit de código: `fbf86ee74e4460103f3844a41f858516ec480063`.
- **Limite técnico:** `flow` e `alu` ainda precisam ser fornecidos como IR previamente traduzido. A rotina não decodifica o microcódigo nativo de controle Xenos, não descobre automaticamente a base BOOL e não é invocada automaticamente por pacotes PM4 de jogos.
- **Validação:** nenhum teste ou build executado nesta rodada; CI e pacote portátil atualizado não confirmados. Nenhum jogo de Xbox 360 comprovado em boot ou gameplay.

## Marco v1.0.34b — resolução de endereço virtual para constantes BOOL Xenos

- Progresso global registrado: **94%** (de 93% para 94%); índice de andamento do projeto, não percentual de compatibilidade.
- Adicionada `GameSession::load_shader_bool_constants_from_guest_address`: recebe um endereço virtual guest, traduz a faixa completa pelo `AddressSpace::translate_range` com permissão de leitura e encaminha o endereço físico validado à ponte de RAM da v1.0.33b.
- A operação rejeita sessão inativa, quantidade/índice fora do banco BOOL, endereço desalinhado, faixa virtual não contígua ou não mapeada e páginas sem permissão de leitura.
- A tradução usa o mapa de páginas/BAT de software já presente na sessão; não equivale à implementação completa da MMU Xenon nem à tradução via hashed page table.
- Commit de código: `f986fc2c89f71ec3964295ecd828933e5731cedc`.
- **Validação:** não foram executados testes nem build nesta rodada; CI e pacote portátil atualizado não confirmados.
- **Limite:** a sessão agora oferece uma API de ponta a ponta para buscar BOOL constants a partir de VA guest, mas o processador Xenos ainda não chama essa API automaticamente durante a tradução/execução de shaders. A base nativa e a semântica de endereçamento BOOL ainda precisam ser decodificadas. Nenhum jogo de Xbox 360 foi comprovado em boot ou gameplay.


**Windows Xbox 360 Emulator** — emulador experimental do Xbox 360 para Windows x64, com foco em computadores modestos.

> **Versão em desenvolvimento:** v1.0.33b (versão beta experimental; ainda não é uma versão estável). O projeto ainda não executa jogos de Xbox 360.

## Marco v1.0.33b — ponte de constantes BOOL para a RAM física da sessão

- Progresso global registrado: **93%** (de 92% para 93%); índice de andamento do projeto, não percentual de compatibilidade.
- Adicionada `GameSession::load_shader_bool_constants_from_guest_ram`, que lê a janela de constantes BOOL diretamente da RAM física ativa da sessão.
- A rotina exige sessão em execução, valida o intervalo do banco BOOL, alinhamento e overflow de endereço, e usa `PhysicalMemory::read` com permissão de leitura antes de atualizar o estado do shader.
- A leitura passa pela API transacional já existente, que valida os valores little-endian como 0 ou 1 e não aplica atualização parcial.
- A função recebe um **endereço físico** (offset da RAM), não um endereço virtual guest. A resolução de mapeamentos virtuais e a descoberta automática da base BOOL a partir do microcódigo Xenos ainda não estão implementadas.
- Commits de código: `778d7e3f3f6c5c729333a249aa075f05fd40b405` (ponte inicial) e `39403153f35bcf8436b2859446ed021d37524eaa` (correção/robustez dos limites).
- **Validação:** não foram executados testes nem build nesta rodada; CI e pacote portátil atualizado não confirmados.
- **Limite:** integração direta à RAM física disponível por API, ainda sem ligação automática ao caminho de execução dos shaders/command processor. Nenhum jogo de Xbox 360 foi comprovado em boot ou gameplay.


**Windows Xbox 360 Emulator** — emulador experimental do Xbox 360 para Windows x64, com foco em computadores modestos.

> **Versão em desenvolvimento:** v1.0.32b (versão beta experimental; ainda não é uma versão estável). O projeto ainda não executa jogos de Xbox 360.
>
> **Marcos v0.7b validados em 24/11/2026:** testes de branches PowerPC `BCLR`/`BCCTR`, incluindo variantes com link, condições CR, destinos LR/CTR e semântica de CTR/LR passaram na CI #549 e #550. Isso valida apenas os testes do interpretador; não comprova boot de homebrew ou XEX comercial, assinatura RSA ou compatibilidade com jogos.

## Marco v1.0.32b — leitura de constantes BOOL da memória guest

- Progresso registrado: **92%** (de 91% para 92%).
- Adicionada `load_bool_constants_from_guest_memory`, que lê constantes BOOL de 32 bits em little-endian a partir de um snapshot da memória guest.
- A rotina recebe o endereço-base representado pelo snapshot, o endereço guest da janela e o índice inicial do banco BOOL.
- Valida alinhamento, endereço anterior à base, extensão do snapshot, quantidade de constantes e valores canônicos 0/1 antes de alterar o estado.
- A atualização permanece transacional: qualquer entrada inválida preserva o banco BOOL anterior.
- Commit: `c19cf54964598a71cdcb2446628109713ac8184e`.
- **Validação pendente:** nenhum teste ou build executado nesta rodada; CI e pacote portátil não confirmados.
- **Limite:** a API consome um snapshot fornecido pelo chamador; ainda não está conectada diretamente ao objeto de memória da sessão nem resolve automaticamente o endereço nativo BOOL a partir do microcódigo. Nenhum jogo de Xbox 360 foi comprovado em execução.

## Marco v1.0.31b — carregamento validado da constante BOOL guest

- Progresso registrado: **91%** (de 90% para 91%).
- Adicionada `XenosShaderProgram::load_bool_constants` para carregar uma janela de constantes BOOL guest no estado do shader, usada pelos desvios condicionais implementados no marco anterior.
- O carregamento valida o intervalo completo e aceita apenas valores booleanos canônicos (0 ou 1).
- A atualização é transacional: prepara uma cópia do banco e só substitui o estado após validar todos os valores, evitando atualização parcial em entrada inválida.
- O chamador ainda precisa resolver a base/endereço da constante BOOL nativa antes de invocar a rotina.
- Commit: `ec9ae2364e7c67df6f0106980f530a98e4219d60`.
- **Validação pendente:** nenhum teste ou build executado nesta rodada; CI e pacote portátil não confirmados.
- **Limite:** isso conecta uma API segura de carga ao banco BOOL do shader, mas não implementa leitura do banco BOOL a partir da memória guest nem montagem automática dos blocos condicionais nativos. Nenhum jogo de Xbox 360 foi comprovado em execução.

## Marco v1.0.30b — predicação BOOL nativa no executor de shaders

- Progresso registrado: **90%** (de 89% para 90%).
- O estado do shader agora mantém 256 constantes booleanas separadas dos registradores vetoriais.
- O executor de fluxo ganhou desvios `BranchBoolTrue` e `BranchBoolFalse`, com validação do índice BOOL e do destino IR.
- O tradutor ganhou `translate_conditional_predicate`: converte registros nativos `COND_EXEC`, `COND_EXEC_END`, `COND_EXEC_PRED` e `COND_EXEC_PRED_END` em um desvio BOOL, recebendo do montador o destino IR já resolvido.
- O destino é fornecido pelo montador de fluxo; esta mudança não presume que os campos nativos `address`/`count` sejam diretamente um índice IR.
- Commits: `f3a07522352620f88b31b75d66b40a8e2be2298c` (executor BOOL) e `f489b90221c1db20f1e789b9befdd46e071904d5` (tradução do predicado).
- **Validação pendente:** nenhum teste ou build executado nesta rodada; CI e pacote portátil não confirmados.
- **Limite:** ainda falta montar o fluxo completo com resolução real dos blocos/endereços nativos, semântica de `predicate_clean` e integração de predicados com loops/chamadas. Nenhum jogo de Xbox 360 foi comprovado em execução.

## Marco v1.0.29b — tradução nativa parcial de EXEC/EXEC_END Xenos

- Progresso registrado: **89%** (de 88% para 89%).
- Adicionada uma ponte que transforma registros nativos de controle de fluxo `EXEC` e `EXEC_END` em operações ALU do IR, usando os endereços e contagens decodificados.
- O tradutor valida os limites de cada intervalo contra a quantidade de slots ALU disponíveis e encerra o fluxo explicitamente em `EXEC_END`.
- `NOP` e metadados `ALLOC` podem ser ignorados no subconjunto atual; desvios condicionais, chamadas e loops são rejeitados deliberadamente, sem achatá-los em execução linear incorreta.
- Commit de código: `a82c0e4d7a5361ad0b803c859aa158d106ee3880`.
- **Validação pendente:** nenhum teste ou build foi executado nesta rodada; CI e pacote portátil não estão confirmados.
- **Limite:** tradução nativa parcial, não decodificação/execução completa do ISA de controle Xenos. Predicação, semântica de loops/calls, alocação real de registradores e boot de jogos de Xbox 360 continuam sem comprovação.

## Marco v1.0.28b — destino de saída dos loops no fluxo de shader Xenos

- Progresso registrado: **88%** (de 87% para 88%).
- O estado de execução de fluxo agora mantém o endereço de saída de cada nível de loop, além do início e do contador de iterações.
- `LOOP_END` retorna ao início enquanto houver iterações; ao concluir, salta para o destino definido em `LOOP_BEGIN.target`, em vez de assumir que a próxima instrução após `LOOP_END` é sempre a saída.
- A mudança corrige a semântica de loops aninhados e blocos cujo destino de saída contém instruções após o marcador de fim.
- Commit de código: `2e49a969e587d27ba3abad190fe3c373232f666d`.
- **Validação pendente:** não foram executados testes nem build nesta rodada; CI e pacote portátil não estão confirmados.
- **Limite:** continua sendo execução de fluxo IR previamente traduzido. Não implementa ainda a decodificação bruta de EXEC/COND_EXEC/LOOP nativos do microcódigo Xenos e não comprova boot de jogos de Xbox 360.

## Marco v1.0.27b — controle de fluxo conectado ao vertex shader Xenos

- Progresso registrado: **87%** (de 86% para 87%).
- O processador de comandos agora aceita um programa de controle de fluxo IR para o estágio de vértices e executa suas instruções ALU associadas por vértice.
- O executor conectado suporta os nós IR existentes: ALU, desvios condicionais, salto, chamada/retorno, início/fim de loop e término, com pilhas limitadas e orçamento de instruções.
- Adicionada uma ponte para carregar ALU vetorial nativa de 96 bits, traduzi-la para o IR já suportado e associá-la a um cronograma de fluxo previamente traduzido.
- Cada vértice inicia com PC, pilha de chamadas e pilha de loops novos; constantes e bindings de textura do estado inicial são preservados.
- Commits: `4f92edc0ef0bba29b27ebb0f67eea9bc206652b6` (integração do executor de fluxo), `82dd086845fe72c1c7e5ba2ee42be821f435dc76` (ponte de ALU nativa), `80180c8301a128d499d0058911289e0d24518580` (versão do executável).
- **Validação pendente:** nenhum teste ou build foi executado nesta rodada; CI e pacote portátil não estão confirmados.
- **Limites:** o cronograma de fluxo ainda precisa ser traduzido a partir das instruções nativas Xenos; a ponte atual recebe o cronograma IR já traduzido. Semântica detalhada de EXEC/COND_EXEC, predicação, BOOL constants, ALU escalar, alocação de temporários e export nativo ainda não está completa. Nenhum jogo de Xbox 360 foi comprovado em boot ou gameplay.

## Marco v1.0.26b — execução contínua por quadro e vertex shader IR conectado

- Progresso registrado: **86%** (de 85% para 86%).
- A sessão Xenon ganhou `run_frame`: executa vários quanta limitados por chamada, preservando a troca de threads, avanço do relógio virtual, consumo do ring buffer Xenos e propagação de falhas entre fatias.
- A janela agora solicita quatro quanta de até 20.000 instruções por atualização do jogo, em vez de apenas um quantum. O limite mantém a execução convidada limitada por chamada e evita monopolizar indefinidamente a thread da interface.
- O processador Xenos agora aceita um programa de vertex shader no IR de software, inicializa os registradores de entrada com atributos buscados da memória guest, executa o programa e encaminha os registradores de saída ao estágio de transformação/clipping/rasterização.
- Foi conectado um caminho de carregamento para o subconjunto de ALU vetorial nativa já traduzível: slots de três DWORDs são decodificados e traduzidos para o IR antes de serem instalados no estágio de vértices.
- Commits: `1ad745bf8d29f60778e8bf8e6d4e75d0e640cddf` (execução de vertex IR), `d8392653c1da912aa681c47b68fa12813d919206` (conexão da tradução ALU), `93d24c38e3fc3e4c575a83f3d000f4ae8ff1afa8` (quanta por quadro), `2caaf673c9317e12fc363736e48f41dfcd6f4bd5` (integração na janela) e `79539ff594bb62f68d8d6743c98e255d8c3e7b4f` (versão do executável).
- **Validação pendente:** não foram executados testes nem compilação nesta rodada. CI, executável portátil e artefato de download não estão confirmados.
- **Limites:** a tradução ainda cobre somente o subconjunto vetorial aceito pelo tradutor; controle de fluxo nativo, ALU escalar, predicação e vários modos de operandos permanecem incompletos. A execução por quadro amplia o trabalho por atualização, mas não garante que um título passe do boot. Nenhum jogo de Xbox 360 foi comprovado em gameplay.

## Marco v1.0.25b — clipping homogêneo de linhas no pipeline Xenos

- Progresso registrado: **85%** (de 84% para 85%).
- Implementado clipping homogêneo de segmentos contra os seis planos do volume de visão, usando o mesmo intervalo de profundidade `[0,w]` e limites laterais ([-w,+w]) do pipeline de triângulos.
- A rotina interpola posição, cor e coordenadas de textura nos pontos de entrada/saída; segmentos totalmente fora do volume são descartados sem falhar o processamento.
- O caminho de renderização de primitivas lineares agora aplica esse clipping antes da conversão para tela e da rasterização, em vez de descartar linhas que cruzam o plano do observador.
- Commits: `ad8c9b10e8a203e1b1c4c5d42365f131ed66af18` (clipping) e `3220fa2308faff5b862c32a5cb0afd5665ab40a9` (integração no command processor).
- **Validação pendente:** não foram executados testes manuais ou CI nesta rodada; build e pacote portátil não estão declarados como aprovados.
- **Limite:** isso amplia o tratamento de primitivas lineares no renderer experimental. Não completa shaders Xenos, estados de rasterização, GPU integral ou boot de jogos de Xbox 360.

## Marco v1.0.24b — validação do intervalo físico completo dos vertex streams

- Progresso registrado: **84%** (de 83% para 84%).
- `XenosVertexPipeline::valid` agora rejeita streams com zero vértices, stride inválido ou intervalo físico que ultrapasse o espaço de endereçamento de 32 bits.
- O cálculo do fim do buffer usa aritmética de 64 bits antes de qualquer fetch, prevenindo overflow de endereço no acesso aos atributos.
- Commit: `526802e35d9b9d03c2970c7bdf7155db02fdb0d0`.
- **Validação pendente:** CI deste commit ainda não confirmada; não há novo pacote portátil aprovado.
- **Limite:** validação de intervalos do vertex stream não significa suporte geral aos shaders Xenos nem comprova execução de jogos de Xbox 360.

## Marco v1.0.23b — validação do intervalo real de vertex fetch

- Progresso registrado: **83%** (de 82% para 83%).
- A montagem de layout VFETCH agora calcula o tamanho do atributo pelo formato decodificado e valida o offset + tamanho dentro do stride.
- Também verifica o último endereço efetivamente acessado (`stride * (vertex_count - 1) + offset + attribute_size`) contra o tamanho declarado do vertex buffer.
- Isso impede aceitar layouts em que o stride total parece caber, mas o atributo deslocado ou largo ultrapassa o buffer.
- Commit: `fea449fe9357f6936d707fdd7b4d3b666a38a373`.
- **Validação pendente:** não há CI concluída confirmada para este commit. Nenhum build, teste ou pacote portátil novo está declarado como aprovado.
- **Limite:** validação do fetch não significa execução completa dos shaders nem compatibilidade de jogos de Xbox 360.

## Marco v1.0.22b — validação de intervalo DMA em DRAW_INDX

- Progresso registrado: **82%** (de 81% para 82%).
- A leitura de índices DMA agora valida o tamanho completo requerido em DWORDs contra o tamanho declarado pelo pacote antes de acessar a memória guest, independentemente do modo de endian.
- A validação evita que formatos com byte swap contornem a checagem de comprimento e causem leitura além do intervalo DMA declarado.
- Commit: `854ba9c1bbf5ff7c55f8ebf4fc91b706883450de`.
- **Validação pendente:** CI ainda não confirmada para este commit. Nenhum build, teste ou pacote portátil novo está declarado como aprovado.
- **Limite:** isso endurece a decodificação de índices; não completa vertex fetch, shaders, rasterização geral nem comprova execução de jogos de Xbox 360.

## Marco v1.0.21b — caminho de DRAW_INDX conectado ao ring buffer Xenos

- Progresso registrado: **81%** (de 80% para 81%).
- O consumo do ring buffer PM4 agora executa streams pelo caminho memory-aware, encaminhando `DRAW_INDX` e `DRAW_INDX_2` ao decodificador que lê índices na memória física guest.
- Foi acrescentada a rotina `execute_stream_with_memory`, preservando a rotina sem memória para streams sintéticos/host-owned.
- Isso conecta a decodificação de índices DMA ao caminho de comandos enviados pelo jogo; não completa ainda vertex fetch, tradução integral de shaders, clipping ou rasterização nativa.
- Commit: `38ddc457ee8c32a04e52ad4550e1b1a635e69302`.
- **Validação pendente:** não há CI concluída confirmada para este commit. Não declarar build, testes ou pacote portátil validados.
- **Limite:** nenhum jogo de Xbox 360 foi comprovado iniciando ou alcançando gameplay.

## Marco v1.0.20b — expiração de timers do scheduler com rollback seguro

- Progresso registrado: **80%** (de 79% para 80%).
- A expiração de esperas temporizadas agora reserva previamente a capacidade da lista de notificações antes de alterar estados de threads.
- Se a reserva falhar, os timers vencidos e as threads bloqueadas permanecem intactos para uma tentativa posterior; se a fila de threads prontas não aceitar uma thread, o timer correspondente não é removido nem a thread marcada como pronta.
- Isso evita a transição parcial em que uma thread poderia ficar pronta sem notificação correspondente ao runtime. A mudança melhora a segurança de alocação do scheduler, não implementa preempção real nem relógio de hardware.
- Commits: `2860808cc02ca88c29b5d1a337869bede16d0a67` e `56f78640fd7bcbe096ed116f138c1ba09a32feb4`.
- **Validação pendente:** a CI destes commits ainda não foi confirmada. Não declarar build, testes ou pacote portátil aprovados até a execução correspondente terminar.
- **Limite:** nenhuma execução de jogo de Xbox 360 foi comprovada; o objetivo seguinte continua sendo avançar o primeiro boot real e a execução contínua.

## Marco v1.0.19b — registro de espera temporizada na sessão XEX

- Progresso registrado: **79%** (de 78% para 79%).
- A inicialização de `GameSession` agora mapeia a página de thunk dedicada e registra o serviço guest de `KeDelayExecutionThread` (ordinal `0x005A`) no runtime do kernel antes da resolução/execução dos imports do título.
- A integração preserva o registro já existente de `ExCreateThread` e do thunk de saída; o caminho de criação de threads não é substituído pelo novo serviço de espera.
- A espera relativa usa o scheduler convidado e pode bloquear/desbloquear threads pelo temporizador virtual. Prazos absolutos e temporização de parede continuam aproximados; não declarar equivalência temporal completa com o Xbox 360.
- Commit de integração: `36d30e53c9563a21b360926cfb28c51e269d363b`.
- CI #47894808233: Configure, Build e Test concluídos com sucesso em Windows e Ubuntu; no Windows também passaram o diagnóstico de integração Xenon e a geração/upload do pacote portátil.
- **Limite desta versão:** integração do import e pipeline validado não comprovam que um XEX comercial ultrapasse o boot, alcance gameplay ou funcione de ponta a ponta. Nenhum jogo de Xbox 360 está confirmado como executável.

## Marco v1.0.18b — diagnóstico de execução Xenon e imports XEX

- Progresso registrado: **78%** (avanço de 77% para 78%, sem declarar compatibilidade com jogos).
- Commits: `749dc081`, `b1823da4`, `fe4dbe23`, `e10af178` e `ba5c4dbc`.
- O núcleo Xenon expõe PC da instrução, opcode, endereço de falha e vetor de exceção no resultado de cada lote; os testes sintéticos verificam esses dados.
- A interface apresenta os dados de falha para orientar a correção da instrução ou do serviço de kernel que interrompe a inicialização.
- Falhas de resolução de imports XEX agora mostram biblioteca, ordinal e código do erro, quando identificados pelo loader.
- CI do commit `ba5c4dbc922fb4bce5a986a7bcf8e839d3bf297f`: Configure/Build/Test aprovados em Windows e Ubuntu.
- **Limite desta versão:** o marco valida instrumentação e diagnóstico, não a execução de jogos de Xbox 360. O próximo objetivo é usar os diagnósticos para corrigir a primeira falha real de boot e alcançar a primeira tela de jogo.

## Validação complementar v1.0.17b — correção do reconhecimento de ISO Xbox clássico

- Commit: `8761a33b7389f43ef8a4cc5969e9d25c2a54b36c`.
- Corrigida a chamada ao leitor XDVDFS: o caminho ISO é convertido explicitamente para `std::string`, conforme a assinatura da interface `IsoImage::open`.
- CI #47091116000: Configure, Build e Test concluídos com sucesso em Windows e Ubuntu; no Windows também passaram o diagnóstico de integração Xenon e a geração/upload do ZIP portátil.
- Artefato Windows: [Onix360-Windows-x64-Portable](https://github.com/MeiKinosaki/Onix360/actions/runs/47091116000/artifacts/15711285748); SHA-256: `8d16b11ae681f0acf402b4e7427accf708d71ed5eab4555d5806a3100ae2e324`.
- Esta validação confirma a correção de compilação e os testes automatizados do commit. A inspeção XBE continua limitada ao reconhecimento do cabeçalho; não comprova carregamento/execução XBE, boot de jogos Xbox original ou compatibilidade com jogos.
- A versão permanece **v1.0.17b** e o progresso registrado permanece **77%**; esta é uma correção de build/integração, sem novo marco funcional independente.

## Marco v1.0.17b — Save State v6 com VSCR validado em Windows e Linux

- Commit de implementação/correção validado: `77639abf41d9672c59ed4d024746a4bf7b521fac`.
- Corrigida a validação do tamanho mínimo do payload v6: o VSCR já estava contabilizado no tamanho do bloco CPU, evitando contar os mesmos quatro bytes novamente.
- A leitura/escrita v6 mantém o VSCR do estado CPU e dos contextos de threads; a leitura dos formatos antigos v1–v5 permanece condicional e sem consumir o campo novo.
- CI Push #47041000789 e CI do PR #47041007216: Configure, Build e Test concluídos com sucesso em Windows e Ubuntu.
- Windows também concluiu o diagnóstico de integração Xenon e gerou/enviou o pacote portátil `Onix360-Windows-x64-Portable`.
- Artefato Windows: [ZIP portátil](https://github.com/MeiKinosaki/Onix360/actions/runs/47041000789/artifacts/15687218888); SHA-256: `ce60b224b5bacab3fb14266c1eab57d2067c5ac046bfe485ff7186f35ca658eb`.
- A validação comprova compilação, testes automatizados e empacotamento para este commit. Não comprova save state integral de todos os dispositivos, boot de XEX comercial ou compatibilidade de jogos.
- Progresso global registrado: **77%**. O ponto adicional representa a correção e validação multiplataforma da serialização v6/VSCR, não uma medida de jogos funcionais.

## Marco v1.0.16b — validação VMX em Windows e Linux

- Commit validado: `51caa9bdf87143d9f4103091a55584a5693c5c6e`.
- Corrigidos os vetores esperados dos testes de `VMAXSH` e `VSUBSHS`; esta alteração corrigiu expectativas dos testes, sem modificar a implementação das instruções.
- CI #47038341332: Windows e Ubuntu concluíram Configure, Build e Test com sucesso.
- Windows também concluiu o diagnóstico de integração Xenon e gerou/enviou o pacote portátil `Onix360-Windows-x64-Portable`.
- Artefato #15686591950; SHA-256: `6846e47f4f8ad0bc43016614721b98bb68e77eb724b971ba9793c134a5d7e412`.
- Esta promoção registra a validação multiplataforma do conjunto de testes VMX existente. Não significa cobertura completa de VMX/VMX128, não comprova FPU completa e não comprova boot de XEX ou jogos de Xbox 360.
- Progresso global registrado: **76%**. O ponto adicional representa a validação automatizada do subconjunto VMX e do pacote Windows, não compatibilidade de jogos.

## Marco v1.0.15b — redução de memória temporária no loader XEX

- O loader agora consulta o campo PE `SizeOfImage` sem alocar o buffer completo de imagem mapeada.
- A memória física temporária da transação é dimensionada pelo prefixo necessário até o fim da imagem mapeada, em vez de usar o tamanho do conteúdo transformado do XEX como estimativa.
- A mudança evita uma reserva excessiva em casos nos quais o conteúdo transformado e o tamanho da imagem mapeada diferem. Não representa redução global de RAM do emulador nem resolve todos os casos de pressão de memória.
- CI #47030157375 concluiu com sucesso em Windows e Ubuntu: build e CTest aprovados em ambas as plataformas; Windows também gerou o pacote portátil.
- Windows: **60/60 testes aprovados**; o teste sintético `onix360_xex_synthetic_boot_tests` passou novamente.
- Artefato: `Onix360-Windows-x64-Portable`, SHA-256 `d73c0f0393f626633596fa86c1910136969175ac48c5296f1a712330c377158d`.
- Esta validação cobre código e fixtures sintéticas. Não comprova boot de XEX comercial nem compatibilidade de jogos.
- Progresso global registrado: **75%**. O ponto adicional representa a melhoria delimitada no uso de memória temporária e a validação multiplataforma, não uma medida de jogos funcionais.

## Marco v1.0.14b — validação cruzada de build e testes

- A CI da execução #47023635214, no commit `19eda8552510f8cf4febeb5d34746ce9f7d061ad`, concluiu com sucesso em Windows e Ubuntu.
- Windows: Configure, Build, diagnóstico de integração Xenon, Test e geração/upload do ZIP portátil concluídos com sucesso.
- Ubuntu: Configure, Build e Test concluídos com sucesso; etapas exclusivas de Windows foram ignoradas.
- Artefato Windows: `Onix360-Windows-x64-Portable`, SHA-256 `2431608eee73646754a03a830374c768a1adbd9380a51e8b46a1f19f90d793df`.
- Esta promoção registra a validação cruzada do estado atual do código. Não adiciona, por si só, compatibilidade de jogos, boot de XEX comercial ou novas capacidades de emulação.
- Progresso global registrado: **74%**. O avanço de 1 ponto representa a redução de risco de build/testes multiplataforma, não uma medição de jogos funcionais.


## Marco v1.0.13b — recuperação e integridade dos Save States

- A CI do commit `00d2ca159f4ee9c8c7a31f2de34f23e71bdbf7cc` concluiu com sucesso em Windows e Ubuntu.
- Windows: Configure, Build, diagnóstico de integração Xenon e CTest concluídos; **58/58 testes aprovados**.
- Ubuntu: Configure, Build e CTest concluídos; **57/57 testes aprovados** (o teste específico do dispositivo Direct3D 11 só é executado no Windows).
- O pacote `Onix360-Windows-x64-Portable.zip` foi gerado e publicado como artefato da execução #46919704472 (artefato #15625597757).
- Os testes incluem recuperação de backup, rejeição de backup inválido, integridade dos slots, exclusão de backups associados e estados visuais dos slots.
- Esta validação confirma compilação, testes automatizados e empacotamento portátil; **não comprova boot de XEX real nem execução/compatibilidade de jogos de Xbox 360**.
- O progresso global permanece em **73%**: a validação estabiliza o subsistema, mas não transforma o snapshot parcial em save state integral nem adiciona execução de jogos.

## Frente permanente: estabilidade e redução de pressão de memória

O desenvolvimento geral do Onix360 passa a incluir, em paralelo à CPU Xenon, GPU Xenos, kernel, áudio, controles e interface, uma frente dedicada a reduzir travamentos e encerramentos causados por falta de memória.

Objetivos técnicos:
- Medir o uso de memória do próprio processo e acompanhar picos, crescimento ao longo da sessão e falhas de alocação, sem confundir RAM livre do sistema com memória efetivamente usada pelo emulador.
- Evitar cópias de buffers e alocações temporárias repetidas nos caminhos de carregamento XEX, memória guest, renderização, áudio e biblioteca.
- Definir limites e políticas de cache para capas, metadados, shaders e outros recursos; liberar recursos que não estejam em uso.
- Tratar falhas de alocação e pressão de memória com erros recuperáveis, rollback seguro e mensagens claras, evitando corrupção de estado ou encerramento inesperado.
- Revisar dimensionamento e crescimento de RAM guest, snapshots/save states e buffers de I/O para impedir reservas desnecessárias e picos abruptos.
- Criar testes de stress e de falha de alocação, incluindo sessões longas, carregamento repetido de títulos e limites artificiais de memória.
- Validar consumo, estabilidade e regressões em builds Windows x64; manter compatibilidade com computadores modestos de até 4 GB de RAM e não introduzir dependência de AVX/AVX2.

Critério de conclusão: cada melhoria deve ter medição antes/depois ou teste reproduzível, CI aprovada e distinção explícita entre redução de uso, tratamento de falha e estabilidade observada. A inclusão desta frente no plano **não significa que a otimização já esteja implementada ou comprovada**.

## Interface: configurações transferidas para os menus superiores

- A tela central de configurações deixou de exibir abas e controles de ajuste; agora informa que as opções estão nos menus superiores.
- O menu **Configurações** agrupa perfis de compatibilidade e desempenho, renderer/escala/VSync, modo de CPU, latência de áudio, zona morta e mapeamento de controles, além do registro detalhado e caminhos da biblioteca.
- As seleções atualizam os valores mantidos pelo frontend e são gravadas em `Onix360-data/configs/settings.ini`.
- Limite importante: vários valores ainda não estão conectados a backends efetivos de CPU, GPU, áudio e execução; a transferência para os menus não transforma esses subsistemas em recursos funcionais.
- A alteração visual ainda precisa de validação manual no Windows; a CI verifica compilação e testes automatizados, não a aparência real da janela.

## Sessão XEX: isolamento de estado por título

- `GameSession::stop()` agora descarta primeiro o `XenonCore` e reinicializa o `KernelRuntime` antes de liberar a RAM, evitando que serviços, imports/thunks e contextos de threads de um título anterior permaneçam ativos ao abrir outro.
- Foi ampliado `tests/game_session_lifecycle_tests.cpp` para repetir uma tentativa de abertura XEX inválida e verificar que a sessão não herda a identidade do título anterior.
- A validação da alteração depende da CI do commit atual; a limpeza do runtime não comprova, por si só, inicialização de XEX comercial.

## Validação complementar da v1.0.13b

- Corrigido o rollback da espera de semáforo: se o scheduler não conseguir bloquear a thread convidada, a inscrição dessa thread na fila de espera é cancelada e o runtime retorna `InvalidObject`, evitando deixar uma espera órfã.
- CI do commit `e89872f` concluída com sucesso em Windows e Ubuntu. No Windows passaram Configure, Build, diagnóstico de integração Xenon, Test e geração/upload do ZIP portátil; no Ubuntu passaram Configure, Build e Test (etapas específicas de Windows foram ignoradas).
- Esta validação confirma compilação e testes automatizados do estado atual; não comprova boot de XEX nem execução de jogos de Xbox 360.

## Pesquisa da ABI de sincronização guest

- Adicionadas notas documentadas para os layouts big-endian de `X_KEVENT` (0x10 bytes) e `X_KSEMAPHORE` (0x14 bytes), tipos de evento observados, posições dos argumentos PowerPC e limites ainda não implementados.
- A pesquisa usa as tabelas e shims públicos do Xenia e a lista de ordinais Xbox 360. Ela prepara a implementação dos handlers, mas não registra imports nem altera a compatibilidade funcional.
- Documento: `docs/kernel-sync-abi.md`.

## Metadados de sincronização do kernel

- Adicionados ao catálogo seis nomes/ordinais Xbox 360: `KeInitializeEvent` (0x70), `KeInitializeSemaphore` (0x74), `KeReleaseSemaphore` (0x88), `KeResetEvent` (0x8F), `KeSetEvent` (0x9D) e `KeWaitForSingleObject` (0xB0).
- O teste `xboxkrnl_export_metadata_tests` verifica nomes, tipos, busca sem distinção de maiúsculas/minúsculas e rejeição de ordinal adjacente não cadastrado.
- Isto é apenas catálogo de metadados. Os handlers, layouts dos objetos guest, timeout e ABI das rotinas ainda não foram implementados; os imports continuam sem suporte executável até o registro de handlers.
- A nova CI deste conjunto de commits ainda não foi confirmada nesta atualização.

## Marco v1.0.13b

- Progresso global registrado: **73%**.
- O `XenonCore` registra o serviço convidado `XamInputGetState` e consulta o backend XInput durante a chamada do guest, usando o número de pacote nativo (`dwPacketNumber`) e gravando a estrutura no endereço convidado por meio do caminho de memória do núcleo.
- CI dos commits `665e6ed` e `95923f6`: compilação, testes e pacote portátil Windows passaram; Ubuntu também compilou e passou nos testes.
- Limite: isso valida o serviço em testes automatizados e sua integração no núcleo; não comprova leitura de controle físico durante um jogo de Xbox 360 nem compatibilidade de jogos.

## Marco v1.0.11b

- Progresso global registrado: **72%**.
- O serviço XAM `XamInputGetState` agora recebe snapshots atualizados por uma interface de backend compatível com XInput, incluindo número de pacote (`dwPacketNumber`) e limpeza do estado quando o controle não responde.
- Teste headless usa backend simulado para verificar atualização de snapshot; os testes também cobrem serialização big-endian de 16 bytes, tradução do endereço virtual, índice inválido e dispositivo desconectado.
- CI dos commits de integração (`510752d`, `b3ce496`, `4fa33c2`, `a032a9e`) e correção de alinhamento (`7229477`) concluída com sucesso em Windows e Ubuntu.
- Limite: a interface do dashboard já consulta XInput para navegação, mas o contexto XAM ainda não está conectado a uma sessão de execução de jogo; não comprova leitura de controle dentro de jogos nem compatibilidade com jogos.

## Marco v1.0.10b

- Progresso global registrado: **71%**.
- Adicionada arbitragem explícita entre interrupção externa e interrupção do decrementer (DEC): a interrupção externa, vetor `0x500`, tem prioridade; a requisição DEC, vetor `0x900`, permanece pendente para atendimento posterior.
- Teste sintético verifica a entrega externa primeiro e a entrega DEC após a limpeza da primeira exceção.
- CI de implementação #46288745521 e CI dos testes #46288749644: build e testes passaram em Windows e Ubuntu; diagnóstico de integração Xenon passou no job Windows; pacote portátil Windows x64 foi gerado e enviado como artefato.
- Limite: a arbitragem foi validada no método de estado e nos testes correspondentes; a integração automática com o loop principal da CPU ainda não está comprovada. Não comprova execução de jogos de Xbox 360.

## Marco v1.0.9b

- Progresso global registrado: **70%**.
- Versão promovida após confirmação de CI verde para os três commits de metadados da v1.0.8b: build e testes passaram em Windows e Ubuntu; diagnóstico de integração Xenon e pacote portátil Windows passaram no job Windows.
- Esta promoção registra a versão do projeto; não representa uma nova funcionalidade de emulação nem comprova execução de jogos de Xbox 360.
- A próxima evolução funcional deve ampliar a cobertura do interpretador PowerPC/Xenon com testes sintéticos e validação em CI.

## Marco v1.0.8b

- Progresso global registrado: **69%**.
- Corrigida a detecção da interrupção do DEC: o pedido ocorre na transição do contador PowerPC de não negativo para negativo, sem repetir o pedido enquanto o contador já está negativo.
- O pedido permanece pendente enquanto MSR[EE] está desabilitado e é entregue no vetor `0x900` quando habilitado, com salvamento do contexto em SRR0/SRR1.
- Testes adicionais cobrem transição, entrega, retenção pendente e ausência de falso re-disparo.
- CI #46221353497: build e testes passaram em Windows e Ubuntu; diagnóstico de integração Xenon passou no Windows; pacote portátil Windows x64 foi gerado e enviado como artefato.
- Limite: validação de comportamento sintético do DEC; não comprova execução de jogos de Xbox 360 nem temporização integral do hardware Xenon.

## Marco v1.0.7b

- Progresso global registrado: **68%**.
- O dispatch de serviços do kernel agora aceita handlers com contexto, permitindo que APIs convidadas acessem o núcleo Xenon e a memória física.
- Foi adicionada a metadata de export XAM para `XamInputGetState` (ordinal `0x0191`) e um serviço convidado que valida índice/controlador e ponteiro de memória, serializa o estado de entrada em big-endian e grava o snapshot no espaço de memória convidado.
- Testes cobrem a codificação do estado, registro/resolução do thunk e despacho da chamada guest, incluindo erros de controlador desconectado, índice inválido e endereço inválido.
- CI #46220478694: build e testes passaram em Windows e Ubuntu; diagnóstico de integração Xenon passou no Windows; pacote portátil Windows x64 foi gerado e enviado como artefato.
- Limite: isso valida o caminho sintético/headless e o pipeline, não comprova leitura de controle físico dentro de um jogo de Xbox 360 nem execução de jogos.
 
## Marco v1.0.6b

- Progresso global registrado: **67%**.
- O XenonCore agora possui um snapshot de entrada de controle do host, com ações mapeadas, eixos analógicos normalizados, gatilhos e indicador de conexão.
- A leitura limpa o snapshot quando o controle não está disponível; foi adicionado teste para esse cenário.
- CI do commit `2b749f30ec4c0ed1eacfa2ea96282f7eaecb9f8d`: compilação e testes passaram em Windows e Ubuntu; o pacote portátil Windows x64 foi gerado e enviado como artefato.
- Limite: o snapshot ainda não está ligado às imports da API XInput do kernel convidado. Portanto, não comprova controle dentro de jogos nem execução de jogos de Xbox 360.
- O marco v1.0.6b registra um avanço incremental de infraestrutura, não uma versão estável.

## Marco v1.0.5b

- Marco v1.0.4b validado pela CI em Windows e Ubuntu, incluindo compilação, testes, diagnóstico de integração Xenon e geração do pacote portátil Windows x64.
- Os testes corrigidos de zona morta do controle e a navegação analógica do dashboard foram validados.
- Progresso global registrado: 66%; isso não comprova entrada de controle dentro de jogos, save state integral ou compatibilidade com jogos.

- Incremento validado: integração do XInput ao dashboard, persistência e edição dos mapeamentos, navegação analógica e testes dos limites de zona morta.
- A correção dos vetores de teste foi validada em Windows e Ubuntu; o pacote portátil Windows foi gerado na CI.
- O avanço não comprova entrada de controle dentro de jogos, save state integral ou compatibilidade com jogos de Xbox 360.

- A numeração de versões beta segue o formato `v1.0.5b`, `v1.0.6b`, `v1.0.7b` e assim sucessivamente.
- Este marco é uma prévia de desenvolvimento, não uma declaração de estabilidade ou compatibilidade com jogos.
- A promoção para 1.0.0 estável depende de CI verde em Windows e Linux, pacote portátil Windows gerado, regressões corrigidas e documentação das limitações remanescentes.

## Objetivos

- Windows 10/11 de 64 bits.
- x86-64 com SSE2; AVX/AVX2 não são requisitos.
- Meta de otimização para computadores com até 4 GB de RAM; isso não garante que jogos completos rodem nessa capacidade.
- Arquitetura modular para CPU Xenon, memória, GPU Xenos, áudio e kernel.

## Escopo adicional: Xbox original (Xbox Clássico)

O projeto passa a incluir, além da emulação do Xbox 360, uma frente planejada para compatibilidade com jogos do primeiro Xbox. Esta ampliação de escopo **não significa que o Xbox original já esteja emulado ou que arquivos XBE estejam executáveis**.

### Formatos e identificação de plataforma

- `.xbe`: adicionar detecção, inspeção segura de cabeçalhos/entry point e carregamento de executáveis do Xbox original.
- `.iso`: identificar o tipo de mídia e a plataforma antes de encaminhar o arquivo ao leitor correto; distinguir imagens do Xbox original (incluindo o sistema de arquivos XDVDFS) das imagens Xbox 360 (estruturas de mídia próprias, como XGD).
- Biblioteca: futuramente listar e classificar separadamente jogos Xbox original e Xbox 360, sem confundir um XBE com XEX nem tratar toda ISO como se fosse da mesma plataforma.
- Preservar a leitura dos formatos Xbox 360 já existentes e evitar regressões no carregamento XEX/ISO atual.

### Componentes necessários para emulação do Xbox original

1. CPU x86 compatível com o Pentium III personalizado do console, incluindo instruções, exceções, interrupções e temporização.
2. Memória unificada, mapa de endereços, DMA e dispositivos do chipset MCPX.
3. GPU NVIDIA NV2A, comandos gráficos, shaders e memória de vídeo.
4. Kernel do Xbox original, chamadas de sistema, threads, sincronização, APIs XAPI e serviços de sistema.
5. Áudio, controles, armazenamento, mídia XDVDFS e inicialização/autenticação do executável.
6. Testes separados para parsing XBE, inspeção de ISO/XDVDFS, boot de homebrew e, somente quando houver evidência, compatibilidade de jogos de Xbox 360.

### Estado desta ampliação

- **Planejado:** suporte a XBE, identificação de ISO por plataforma e emulação do hardware/kernel do Xbox original.
- **Já existente no projeto:** núcleo experimental voltado ao Xbox 360, incluindo leitor/inspeção de XEX e leitores de mídia já documentados nas seções anteriores.
- **Ainda não implementado nem validado por esta alteração:** carregamento/execução de XBE, emulação completa do Pentium III/NV2A/MCPX, boot de jogos do Xbox original e compatibilidade com jogos.
- Esta ampliação de escopo não altera a versão v1.0.17b nem o progresso registrado de 77%; esses números só mudam após implementação e validação técnica real.

## Biblioteca de jogos em unidades USB

- Atualmente, a biblioteca pesquisa arquivos `.iso` e `.xex` na pasta portátil `Onix360-data/roms` e também nas raízes de unidades removíveis montadas pelo Windows (incluindo pendrives USB). A inclusão de `.xbe` e a classificação de ISO por plataforma fazem parte da ampliação planejada para Xbox original; ainda não estão implementadas.
- A lista combina várias raízes, evita entradas duplicadas e ignora diretórios sem permissão.
- A biblioteca é atualizada ao conectar/remover uma unidade removível e manualmente com **F5** na tela Biblioteca.
- A detecção automática cobre unidades que o Windows classifica como removíveis; discos USB classificados como fixos e compartilhamentos de rede não são varridos automaticamente.
- Importante: encontrar um arquivo no USB não significa que o jogo já possa ser executado. Nesta versão, XEX pode ser lido/inspecionado; execução real de XEX e inicialização de jogos ainda não estão implementadas/validadas.

## Interface e relógio em tempo real

- O dashboard Win32 mantém o tema escuro azul/ciano e agora exibe no cabeçalho a hora local do Windows em formato 24 horas (`HH:MM:SS`) e a data (`DD/MM/AAAA`).
- A interface atualiza o relógio com um timer Win32 de 1 segundo e consulta `GetLocalTime`; não depende de internet nem de sincronização externa.
- A formatação está isolada em `include/onix360/ui/clock_display.hpp` e possui teste determinístico em `tests/clock_display_tests.cpp`.
- O relógio não altera a temporização do hardware emulado: é apenas um relógio de interface.

## Estado de desenvolvimento e limites

- O núcleo tem implementações experimentais de CPU PowerPC, MMU/memória, kernel/heap, parser XEX, leitores ISO/STFS/SVOD, framebuffer/comandos Xenos, áudio, controles e save states.
- A FPU PowerPC recebeu despacho por XO completo para `FNEG`, `FMR`, `FNABS` e `FABS`, com testes sintéticos; isso não representa compatibilidade integral com IEEE-754 ou com a FPU Xenon.
- Os dez slots de save state armazenam snapshots do subconjunto atualmente serializado; não representam ainda um estado integral de todos os dispositivos.
- A MMU hashed page table é um modelo PowerPC experimental, não uma implementação completa da MMU específica do Xenon.
- O renderer Direct3D 11 é inicial; Vulkan, Direct3D 12 e OpenGL não devem ser considerados backends nativos completos.
- O pipeline XEX, imports/exports, segurança/assinatura, GPU Xenos, XMA, kernel/XAM e compatibilidade ainda têm lacunas substanciais.
- Não declarar execução de XEX real, boot de jogos, build ou testes aprovados sem evidência de execução correspondente. Esta etapa não executa XEX nem jogos reais.

## CPU Xenon: incrementos recentes em validação

- O interpretador recebeu operações PowerPC de controle do FPSCR: `MCRFS`, `MTFSB0`, `MTFSB1` e `MTFSFI`.
- O subconjunto VMX recebeu comparações vetoriais por igualdade e maior que, para elementos de 8, 16 e 32 bits, com variantes assinadas e não assinadas.
- Foram adicionados testes sintéticos para essas instruções e corrigidos vetores de regressão de FPU/exceções.
- Esses incrementos estão submetidos à CI. Até a conclusão da execução, não são declarados como validados; esse registro descreve uma etapa histórica e não a versão atual.

## VMX: estado de condição das comparações

- Comparações vetoriais de inteiros e ponto flutuante atualizam CR6 quando o bit Rc está ativo.
- CR6 distingue vetor totalmente verdadeiro, totalmente falso e resultado misto.
- Testes sintéticos cobrem os três estados; a execução permanece sujeita à CI.

## VMX: operações de splat adicionadas

- `VSPLTB`, `VSPLTH` e `VSPLTW`: selecionam um elemento de VA e o replicam nos 128 bits de VD.
- `VSPLTISB`, `VSPLTISH` e `VSPLTISW`: estendem o imediato assinado de 5 bits e o replicam por todos os elementos do vetor.
- Testes sintéticos cobrem seleção de byte/halfword/word e extensão de imediato negativo.
- O suporte continua parcial: isso não equivale a implementar toda a ISA VMX nem comprova execução de jogos.

## Armazenamento de arquivos de convidado e save slots

- O sistema de arquivos de convidado agora cria arquivos dentro do sandbox, enumera entradas imediatas de diretórios e da raiz, renomeia arquivos e remove arquivos sem handles abertos.
- Caminhos continuam normalizados e protegidos contra traversal; nenhuma operação permite acesso arbitrário ao sistema de arquivos do host.
- Os dez slots agora expõem enumeração separada de slots ocupados e disponíveis e usam a extensão `.onix360`.
- O snapshot continua parcial: CPU, RAM, permissões de páginas, mapeamentos/MMU, scheduler de threads e objetos de sincronização são serializados; GPU, áudio, dispositivos, heap do kernel, bindings de imports/thunks e estado do sistema de arquivos convidado ainda não estão incluídos.
- Os novos testes foram enviados à CI e aguardam validação.

## Build e testes

Configure com CMake 3.20+ e execute o conjunto CTest. A CI deve validar o build/testes; a existência de alvos no CMake não significa que tenham sido executados ou aprovados.

## CPU PowerPC: instruções adicionadas nesta rodada

- `MCRXR` transfere SO/OV/CA do XER para um campo CR e limpa esses três bits no XER.
- `EXTSW` estende o sinal do word de 32 bits para 64 bits.
- `POPCNTB` conta bits por byte; `POPCNTW` e `POPCNTD` contam bits em word e doubleword.
- `ISEL` seleciona um registrador ou zero conforme um bit do CR.
- Testes sintéticos foram adicionados para os resultados, seleção de CR e atualização do XER. A anotação é histórica; consultar a execução de CI vinculada ao commit correspondente.

## Marco v1.0.3b — CNTLZW

- O interpretador PowerPC implementa `CNTLZW`, contando zeros à esquerda nos 32 bits inferiores do registrador de origem.
- Testes sintéticos cobrem um valor com três zeros à esquerda e o caso de word igual a zero (resultado 32).
- A implementação e os testes foram enviados ao repositório; esta anotação é histórica e não substitui a CI dos commits atuais.

## Cobertura adicional do registrador de condição PowerPC

- `RLWIMI` e `RLWNM`: rotação de word com inserção/máscara.
- `MCRF`: cópia de campos do Condition Register.
- Operações lógicas CR: `CRAND`, `CRANDC`, `CREQV`, `CRNAND`, `CRNOR`, `CROR`, `CRORC` e `CRXOR`.
- Testes sintéticos foram adicionados; a execução na CI desta revisão ainda precisa ser confirmada.

## Histórico técnico de marcos anteriores

- Os incrementos históricos do interpretador PowerPC incluem ISEL, MCRXR, EXTSW, POPCNTB/W/D, RLWIMI, RLWNM, MCRF e operações lógicas do CR.
- Os registros de v1.0.3b acima são históricos; a versão corrente documentada é v1.0.8b.
