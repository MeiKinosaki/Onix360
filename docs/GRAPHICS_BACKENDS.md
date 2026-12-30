# Onix360 — backends gráficos da Xenos

## Objetivo e requisitos mínimos

O renderer da Xenos deve poder usar quatro APIs host independentes, sem alterar a semântica observável da GPU Xbox 360:

- **Vulkan 1.2** — backend prioritário para controle explícito de recursos, sincronização e submissão de comandos.
- **OpenGL 4.6 Core** — backend alternativo para sistemas/drivers nos quais Vulkan não esteja disponível.
- **Direct3D 12** — backend nativo adicional para controle explícito de filas, recursos e sincronização.
- **Direct3D 11** — backend já existente a preservar durante a migração.

A seleção padrão será **Automático**. A configuração manual deve permitir Vulkan 1.2, OpenGL 4.6, Direct3D 12 e Direct3D 11. Se a API solicitada não estiver disponível, a interface deve informar a causa e aplicar o fallback configurado; nunca deve anunciar uma API como disponível apenas porque existe um enum ou uma opção de menu.

## Separação obrigatória de responsabilidades

A implementação deve manter uma camada comum independente da API host:

1. **Xenos command processor:** decodifica pacotes PM4, valida tamanhos/endereços e atualiza o estado guest.
2. **Xenos resource model:** representa formatos, tiling/swizzle, render targets, texturas, vertex fetch e sincronização conforme a semântica do console.
3. **Shader translation:** traduz os shaders Xenos para uma representação intermediária comum e, depois, para o formato do backend. Não substituir shaders guest por shaders de teste.
4. **Renderer backend:** aloca recursos host, cria pipelines, executa operações traduzidas e apresenta o frame.
5. **Presentation/window:** controla swapchain/contexto, resize, VSync e tratamento de perda/recriação do dispositivo.

Nenhum backend pode interpretar diretamente extensões privadas de teste como se fossem comandos PM4 reais.

## Estado de implementação — Direct3D 11 (30/12/2026)

A branch `gpu/win32-d3d11-swapchain` adiciona criação de dispositivo D3D11 com fallback WARP, uma swap chain DXGI em janela Win32, upload do frame para o backbuffer e redimensionamento por `ResizeBuffers`. O caminho anterior de textura off-screen continua disponível para diagnóstico.

O teste Windows `direct3d11_renderer_device_tests` foi ampliado para criar uma janela de teste, inicializar a swap chain, enviar um frame e redimensionar a apresentação. O loop gráfico da janela agora encaminha frames guest à fábrica HWND. A apresentação D3D11 nativa é usada quando o dispositivo/swapchain inicializa; o caminho Software mantém a pintura GDI. O resize do HWND reposiciona o viewport, enquanto a dimensão do frame guest continua controlando o recurso de upload. Build e execução deste teste ainda dependem do resultado do GitHub Actions.

## Requisitos do backend Vulkan 1.2

- Verificar loader, versão de instância e versão da physical device; exigir suporte efetivo a Vulkan 1.2.
- Enumerar physical devices, filas gráficas, formatos e limites relevantes; expor nome do dispositivo e driver.
- Criar instance, logical device, queue, surface e swapchain com tratamento de resize e perda de superfície.
- Implementar alocação e ciclo de vida de buffers/imagens, views, samplers, descriptor sets, pipelines e command buffers.
- Implementar barreiras, semáforos/fences e sincronização sem reutilização prematura de recursos.
- Tratar ausência de memória de vídeo/host com fallback e liberação determinística.
- Validar shader modules e pipelines; erros de compilação devem gerar diagnóstico legível.

## Requisitos do backend Direct3D 12

- Criar dispositivo D3D12 e verificar nível de recurso, filas e capacidades da GPU.
- Criar command queue, command allocator/list e fence; sincronizar antes de reutilizar recursos.
- Gerenciar heaps, buffers e texturas com estados explícitos e transições corretas.
- Implementar upload de texturas com footprints alinhados e buffers de upload persistentes/reutilizáveis.
- Criar descriptor heaps, root signatures e PSO para os shaders traduzidos da Xenos.
- Implementar swapchain DXGI, resize, VSync, tratamento de device-removed e recuperação/fallback.
- Evitar espera de CPU por frame na implementação final; usar frames em voo e fences por slot.

## Requisitos do backend OpenGL 4.6

- Criar contexto **OpenGL 4.6 Core Profile** e confirmar versão real após a criação.
- Consultar extensões/limites necessários; não assumir que contexto criado equivale a suporte completo.
- Implementar recursos de buffer/textura, framebuffer objects, samplers, shader/program pipeline e sincronização.
- Controlar estado explícito do contexto para evitar vazamento de estado entre etapas.
- Tratar perda/recriação do contexto e falhas de alocação com mensagens claras.

## Configuração e fallback

Opções previstas no menu gráfico:

- Backend: Automático / Vulkan 1.2 / OpenGL 4.6 / Direct3D 12 / Direct3D 11.
- VSync e modo de apresentação.
- Resolução e escala de saída.
- Qualidade de textura e filtros.
- Cache de shaders e compilação assíncrona.
- Limite de memória/cache de GPU.
- Nome da GPU, versão da API e driver ativo.

O modo Automático deve selecionar apenas entre backends efetivamente compilados e inicializados. A preferência inicial será Vulkan 1.2, Direct3D 12, Direct3D 11, OpenGL 4.6 e, por último, renderer de software; a ordem final pode ser ajustada por compatibilidade medida. Um backend que falhar ao criar dispositivo/contexto deve ser removido da seleção da sessão atual e o fallback deve ser registrado.

## Critérios de conclusão por backend

Um backend só pode ser marcado como implementado quando todos os itens aplicáveis forem demonstrados:

1. Dependência/loader detectado no CMake sem tornar a API obrigatória para todos os builds.
2. Código nativo de criação de dispositivo/contexto e apresentação integrado à fábrica.
3. Testes de detecção de capacidade e seleção/fallback.
4. Teste de criação e destruição repetida de dispositivo/contexto.
5. Teste de upload/apresentação de frame off-screen e resize.
6. Teste de sincronização e tratamento de erro/perda do dispositivo.
7. Teste de referência para recursos e shaders Xenos traduzidos.
8. Build e testes aprovados em CI para a plataforma correspondente.

Um teste de framebuffer sintético ou a seleção de um enum não comprova execução correta de comandos Xenos nem compatibilidade com jogos.

## Estado auditado nesta revisão

- A interface comum `IRendererBackend`, a fábrica e a política de seleção existem.
- O renderer de software existe.
- O código D3D11 cria dispositivo e textura off-screen; o próprio código ainda não implementa swapchain/apresentação na janela nem tradução de shaders Xenos.
- D3D12 possui implementação inicial de dispositivo, fila direta, command list, fence e upload de frame para textura off-screen; swapchain e integração de shaders Xenos ainda estão pendentes e a build ainda precisa ser validada.
- **Vulkan 1.2:** foi adicionado um backend inicial de upload off-screen. Ele cria instância/dispositivo, escolhe fila gráfica, aloca staging buffer e imagem RGBA8, envia cópia por command buffer e sincroniza com fence. Ainda não possui surface/swapchain, apresentação em janela, shader translation Xenos, readback/validação do conteúdo da imagem nem recuperação de device loss. O teste dedicado retorna skip quando não existe dispositivo Vulkan 1.2 acessível.
- **OpenGL 4.6:** foi adicionado um backend inicial de upload para textura off-screen, exigindo um contexto Core 4.6 já corrente. Ainda não cria janela/contexto, não faz swap/present na tela, não implementa FBO/pipeline/shader translation Xenos nem recuperação de contexto. O teste dedicado retorna skip quando não há contexto 4.6 corrente.
- O CMake procura Vulkan 1.2 e OpenGL opcionalmente; SDKs ausentes não bloqueiam builds. Quando encontrados, os headers/targets e testes correspondentes são ativados.
- A fábrica tenta os backends compilados em ordem Vulkan, D3D12, D3D11, OpenGL e software, continuando para o próximo quando a inicialização falha. A disponibilidade compilada não garante dispositivo/contexto operacional.
- Os testes Vulkan/OpenGL ainda não substituem testes em hardware e não comprovam renderização de jogos Xenos. A integração dos menus gráficos com esses dispositivos também permanece pendente.

Esses estados só avançam após builds e testes comprovados. Upload off-screen é uma etapa inicial, não um renderer completo nem compatibilidade com jogos.


## Win32 presentation progress (2026-12-30)

- Direct3D 11 now has an HWND-bound DXGI swap chain and RGBA8 back-buffer upload/present path.
- Direct3D 12 now has an HWND-bound flip-discard swap chain, two back buffers, explicit resource-state transitions, GPU fence synchronization, presentation, and resize by recreating size-dependent resources.
- D3D11 and D3D12 window-presentation tests are registered in the existing Windows test suite. These tests are added but remain unverified until the corresponding GitHub Actions jobs execute.
- Vulkan and OpenGL are still off-screen upload backends; their native window surface/context presentation paths are not complete.
- The application dashboard is not yet connected to either native swap-chain backend. The Win32 UI still paints its dashboard and guest framebuffer through the existing GDI path.


## OpenGL Win32 window presentation (2026-12-30)

- The OpenGL backend can now create a native WGL OpenGL 4.6 Core context for an HWND.
- It compiles a small textured-frame shader pipeline, uploads RGBA8 guest frames to a texture, draws a full-window textured quad, and presents with SwapBuffers.
- The Win32 test now exercises context creation, frame presentation, resize, and a second frame; it reports a skip when OpenGL 4.6 is unavailable on the runner.
- This is host-frame presentation only. It does not implement Xenos shader translation, GPU command processing, or connect the main dashboard to the backend.
- Vulkan still has off-screen upload only; native surface/swapchain presentation remains pending.
- OpenGL compilation and runtime validation are pending the queued GitHub Actions run.


## Window-aware renderer factory (2026-12-30)

- Added `create_renderer_for_window(...)` for Win32 applications. It binds the requested D3D12, D3D11, or OpenGL backend to the supplied HWND and falls back to the software backend if native initialization fails.
- Automatic window selection tries D3D12, then D3D11, then OpenGL, and finally software. Vulkan is deliberately not selected by this HWND factory until its surface/swapchain path exists.
- Added a Windows factory test that creates a real HWND and verifies the returned D3D11 backend owns a swap chain.
- The main Onix360 window has not yet switched to this factory; the dashboard still uses its existing GDI presentation path.


## Dashboard integration and pixel format (2026-12-30)

- The guest-frame loop now calls `create_renderer_for_window(...)` when a new framebuffer is ready. Automatic mode tries D3D12, D3D11, then OpenGL, with Software as fallback; the current UI also allows explicit D3D11 and Software selection.
- The child viewport avoids GDI clearing when a native renderer is active. The dashboard remains GDI-rendered and the guest viewport remains a separate child HWND.
- The performance OSD reports the backend actually selected by the factory, or N/D before the first frame/backend initialization.
- Xenos framebuffer storage is packed ARGB32. Before passing pixels to native APIs expecting RGBA8 bytes, the frontend now swaps red/blue channels and includes unit assertions for the conversion.
- Viewport class/window creation and parent resize failures now set a visible status message instead of silently assuming the child window exists.
- The source integration is committed, but all claims of successful compilation, Windows runtime presentation, resize behavior, and visual correctness remain pending CI/hardware validation.

## Renderer selection exposed in the UI (2026-12-30)

- The graphics menu and settings page now expose Automatic, Direct3D 11, Direct3D 12, OpenGL 4.6, and Software.
- Explicit D3D12 and OpenGL selections are passed to the HWND-aware factory; unavailable or failed native initialization falls back to Software and is marked in the performance OSD.
- Vulkan is intentionally not exposed as a windowed option yet because the HWND surface/swapchain implementation is still missing.
- Settings persistence now accepts renderer IDs 0–4, and the settings test round-trips every available UI selection and rejects out-of-range values.
- This menu/persistence work does not imply that all APIs have passed CI or runtime validation.

## Viewport creation fallback (2026-12-30)

- If the dedicated child HWND cannot be created, the dashboard paints guest framebuffer pixels through the legacy GDI path as a fallback. This avoids a blank game area when viewport creation fails.
- The native child-window presentation path remains preferred when the child HWND exists. This fallback does not validate native renderer initialization or game compatibility.
- Compilation and runtime verification remain pending the GitHub Actions result for the current branch head.

## OpenGL shader source correction (2026-12-30)

- Corrected the GLSL source string line endings so shader directives and declarations are separated by actual newline characters when passed to the OpenGL compiler. The previous escaped form could send literal `\\n` sequences and cause shader compilation to fail.
- Corrected the OpenGL test diagnostics to emit normal line breaks.
- This is a source-level correction; successful GLSL compilation and window presentation still require the Windows CI job and runtime verification.

## Vulkan device capability checks and regression coverage (2026-12-30)

- Vulkan physical-device selection now rejects devices whose 2D image limit is smaller than the requested frame or whose optimal-tiled RGBA8 format does not advertise transfer-destination support.
- The Vulkan upload test now covers repeated submissions, rejects mismatched dimensions and undersized frame spans, and reinitializes the renderer at a new frame size before another upload.
- These checks improve capability selection and lifecycle regression coverage. They do not add a Win32 surface/swapchain or prove rendered pixels on screen; CI remains the validation gate.
