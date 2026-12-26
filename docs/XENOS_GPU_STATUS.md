# Xenos GPU implementation status

This note describes the current code path on the
`gpu/native-control-flow-shader-loading` branch. It is an implementation audit,
not a claim of complete Xenos compatibility or successful game execution.

## Native indexed draw path

The memory-aware command-stream entry point,
`XenosCommandProcessor::execute_stream_with_memory`, dispatches
`DRAW_INDX` and `DRAW_INDX_2` to `execute_draw_packet`. The memory-less
`execute_packet` path does not have guest DMA access and is not a substitute
for that entry point.

The current implementation includes:

- bounded guest-memory reads for 16-bit and 32-bit DMA indices;
- Xenos endian conversion for fetched index DWORDs;
- address-wrap and DMA-length validation before index reads;
- auto-index generation for source-select mode 2;
- primitive assembly for triangle lists, fans and strips, point lists, line
  lists, line strips and line loops;
- derivation of a vertex layout from decoded native VFETCH instructions and
  fetch-constant registers when a compatible vertex program is installed;
- index/vertex-range preflight before committing a draw;
- routing a draw through the software vertex, shader, transform and raster
  path when the required layout and memory reader are available.

Immediate-mode source-select mode 1 currently preserves submission metadata
but does not decode its inline vertex payload. Adjacency primitives are retained
as index groups but are not part of the ordinary triangle/line/point raster
path. Other primitive modes are not claimed as implemented.

## Vertex shader installation safety

The native vertex control-flow installation path now stages copies of the
translated flow schedule and ALU image before replacing the live vertex stage.
If either allocation fails, the previous flow program, ALU program, and shader
state are retained. This is an allocation-failure safety property; it does not
change the currently supported native control-flow subset or establish
hardware compatibility. The change is source-level and has not yet been
confirmed by a successful build or test run.

## Native vertex replacement rollback regression

The command-processor tests now capture a snapshot containing an installed
vertex control-flow/ALU pair, submit an invalid empty native replacement, and
compare the active-stage flags plus representative flow and ALU instructions.
This verifies that validation failure at the native-loader boundary does not
discard the previous shader. A separate allocation-failure injection test is
not yet present. The regression is committed as source; compilation and
execution remain unverified.

## Remaining GPU work

The current software renderer is not a complete Xenos implementation. Work
still required includes, at minimum:

1. complete DRAW_INDX initiator/major-mode semantics and all source modes;
2. full vertex-fetch format, endian, swizzle, offset and bounds coverage;
3. geometry-stage and adjacency handling;
4. full native shader control-flow, fetch, export and predicate semantics;
5. Xenos texture tiling/swizzling, formats, mip layouts and filtering coverage;
6. render-target, depth/stencil, blend and multisample register semantics;
7. synchronization, cache, query, event and ring-buffer behavior;
8. validation against captured command streams and real Xbox 360 titles.

## Validation policy

Unit tests in `tests/xenos_command_processor_tests.cpp` exercise indexed DMA
decoding, 16/32-bit indices, DRAW_INDX's visualization token, malformed DMA
ranges, address wrap, invalid vertex indices and automatic VFETCH layout
setup. These test cases document intended coverage; they do not prove that the
current branch's CI passed. A successful synthetic framebuffer test also does
not prove that a commercial game boots or is playable.

Do not mark the GPU complete, publish game compatibility claims, or advance a
release based solely on this implementation note.

## CP interrupt bridge — integração sintética com XenonCore

A regressão em `tests/xenon_core_tests.cpp` agora configura a máscara de
`CP_INT_CNTL`, levanta a fonte RB por meio de
`XenosCommandProcessor::raise_cp_interrupt`, confirma o bit em
`CP_INT_STATUS` e verifica a entrega pela ponte de callback até a interrupção
externa do XenonCore. O teste também separa o ACK da fonte CP (`CP_INT_ACK`)
do reconhecimento do latch externo do processador.

Isso valida a integração de software entre o estado CP modelado e a ponte IRQ
do XenonCore em um cenário sintético. Não valida a condição física que gera
RB/IB interrupts no Xenos, nem estabelece equivalência completa com o
hardware Xbox 360. Execução do teste e CI continuam não confirmadas.
