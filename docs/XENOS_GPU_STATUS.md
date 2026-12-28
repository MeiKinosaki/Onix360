# Xenos GPU implementation status

This note audits the current code on
`gpu/native-control-flow-shader-loading`. It is not a claim of complete
Xenos compatibility or successful execution of commercial games.

## Native indexed draw path

The memory-aware command-stream entry point,
`XenosCommandProcessor::execute_stream_with_memory`, dispatches
`DRAW_INDX` and `DRAW_INDX_2` to `execute_draw_packet`. The memory-less
`execute_packet` path has no guest DMA reader and is not a substitute for
that entry point.

Implemented and covered by synthetic tests:

- bounded guest-memory reads for 16-bit and 32-bit DMA indices;
- Xenos endian conversion for fetched index DWORDs;
- address-wrap and DMA-length validation before index reads;
- auto-index generation for source-select mode 2;
- primitive assembly for triangle lists, fans and strips, point lists, line
  lists, line strips and line loops;
- rejection of Xenos RECTANGLE_LIST (primitive type 0x08) until its
  three-vertex encoding and dedicated vertex-shader expansion are implemented;
- rejection of unused/reserved primitive type 0x09;
- rejection of unsupported major modes and unsupported primitive topologies
  without replacing the last valid draw;
- derivation of a vertex layout from decoded native VFETCH instructions and
  fetch-constant registers when a compatible vertex program is installed;
- index/vertex-range preflight before committing a draw;
- routing supported draws through the software vertex, shader, transform and
  raster path when the required layout and memory reader are available.

Immediate-mode source-select mode 1 preserves submission metadata but does not
decode its inline vertex payload. Xenos primitive type 0x08 is RECTANGLE_LIST;
its three-vertex encoding requires a dedicated vertex-shader expansion path and
is explicitly rejected until that path is implemented. Primitive type 0x09 is
unused/reserved and is rejected. No triangle-adjacency topology is claimed.
Major modes other than linear remain explicitly unsupported and fail closed.

## Vertex shader installation safety

The native vertex control-flow installation path stages copies of the
translated flow schedule and ALU image before replacing the live vertex stage.
If either allocation fails, the previous flow program, ALU program, and shader
state are retained. This is an allocation-failure safety property, not proof
of hardware equivalence.

## Native vertex replacement rollback regression

The command-processor tests capture a snapshot containing an installed vertex
control-flow/ALU pair, submit an invalid empty native replacement, and compare
active-stage flags plus representative flow and ALU instructions. This
verifies that validation failure at the native-loader boundary does not
discard the previous shader. A dedicated allocation-failure injection test
is still absent.

## Remaining GPU work

The software renderer is not a complete Xenos implementation. Remaining work
includes, at minimum:

1. complete DRAW_INDX initiator/major-mode semantics and all source modes;
2. full vertex-fetch format, endian, swizzle, offset and bounds coverage;
3. RECTANGLE_LIST vertex-shader expansion and remaining geometry/tessellation
   primitive handling;
4. full native shader control-flow, fetch, export and predicate semantics;
5. Xenos texture tiling/swizzling, formats, mip layouts and filtering coverage;
6. render-target, depth/stencil, blend and multisample register semantics;
7. synchronization, cache, query, event and ring-buffer behavior;
8. validation against captured command streams and real Xbox 360 titles.

## Validation record

GitHub Actions run #4105 for commit
`4d83fe2f3a00d42cc165af1b5d98bd9cae287db1` completed successfully:

- Windows: build/package succeeded; 76/76 CTest tests passed.
- Linux: build/package succeeded; 73/73 CTest tests passed.
- Portable Windows x64 and Linux x64 artifacts were uploaded.

This validates the repository's current synthetic test suite and the two CI
build environments. It does not validate execution of commercial games,
hardware equivalence, or support for unimplemented Xenos modes. New commits
must receive their own successful CI run before they are marked validated.

Do not mark the GPU complete, publish game compatibility claims, or advance a
release based solely on this implementation note.

## CP interrupt bridge — integração sintética com XenonCore

A regressão em `tests/xenon_core_tests.cpp` configura a máscara de
`CP_INT_CNTL`, levanta a fonte RB por meio de
`XenosCommandProcessor::raise_cp_interrupt`, confirma o bit em
`CP_INT_STATUS` e verifica a entrega pela ponte de callback até a interrupção
externa do XenonCore. O teste também separa o ACK da fonte CP (`CP_INT_ACK`)
do reconhecimento do latch externo do processador.

Isso valida a integração de software entre o estado CP modelado e a ponte IRQ
do XenonCore em um cenário sintético. Não valida a condição física que gera
RB/IB interrupts no Xenos, nem estabelece equivalência completa com o
hardware Xbox 360.
