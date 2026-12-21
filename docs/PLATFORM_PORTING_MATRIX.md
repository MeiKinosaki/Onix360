# Onix360 platform-porting matrix

This document tracks ports of the **Xbox 360 emulator itself**. It does not add
other console emulators to Onix360.

## Status policy

A platform is not considered supported because it appears in this list or has a
build workflow. Each target advances through these gates independently:

1. **Planned** — target and constraints are documented.
2. **Buildable** — the project configures and compiles with that target's
   toolchain.
3. **Host integration** — input, audio, storage, display and lifecycle backends
   work on the target.
4. **Core validation** — CPU, memory, kernel and GPU tests pass on the target.
5. **Runtime validation** — the application starts and can load a controlled
   homebrew/test image.
6. **Game compatibility** — named Xbox 360 titles are tested and their results
   are published individually.

A successful compile is not evidence of game compatibility.

## Target matrix

| Target | Architecture / environment | Current status |
|---|---|---|
| Windows desktop | x86-64, Intel and AMD; SSE2 baseline | Existing primary host target; current implementation remains incomplete |
| Linux desktop | x86-64 | Build/diagnostic path exists; native desktop UI and full host integration are not established |
| Windows ARM64 | ARM64 | Planned; requires an ARM64 toolchain and host backends |
| Linux ARM64 | AArch64 | Planned; requires an AArch64 toolchain and host backends |
| Android | ARM64 / NDK | Planned; requires Android lifecycle, input, audio, storage and graphics integration |
| iOS / iPadOS | ARM64 / Apple toolchain | Planned; requires Apple platform integration and signing/distribution workflow |
| PlayStation 3 | Cell / PPU, RSX, PS3 homebrew SDK | Experimental research target only; no port claimed |
| PlayStation 2 | Emotion Engine / MIPS, GS, PS2 homebrew SDK | Experimental research target only; no port claimed |

## Shared-core boundaries

Keep Xbox 360 emulation logic independent from host operating-system APIs:

- Xenon CPU interpreter/JIT and guest memory model;
- Xbox 360 kernel, XEX and guest services;
- Xenos command processing, shader translation and guest resource formats;
- audio mixing and guest audio decoding;
- controller-independent guest input state;
- save-state serialization and game metadata.

Host-specific implementations should be selected behind narrow interfaces:

- window/display and graphics presentation;
- audio device output;
- controller and keyboard input;
- filesystem paths, save data and configuration;
- application lifecycle, timing and threading.

Do not make a host SDK's presence imply that its renderer or device backend is
implemented. Keep optional backends disabled until their implementation and
tests are present.

## Console-port constraints

### PlayStation 3

The port would need a PS3 homebrew build using the Cell/PPU toolchain, an RSX
presentation backend, PS3 controller/input support, storage integration, and
memory/threading adaptations. The PS3's Cell processor and RSX are not equivalent
to the Xbox 360 Xenon and Xenos. Translating guest CPU and GPU workloads on the
PS3 is a major performance and compatibility challenge. A booting homebrew
binary would not imply that commercial Xbox 360 games run.

### PlayStation 2

The port would need a separate MIPS/Emotion Engine build, GS rendering path,
PS2 controller and memory-card/storage integration, and substantial reductions
or redesigns for memory use, threading and graphics resources. The PS2 is far
below the Xbox 360 in CPU, memory and GPU capabilities. This target is therefore
a research/experimental port; playable Xbox 360 games must not be promised.
The first meaningful milestone is a minimal PS2 homebrew executable that
demonstrates the shared code can be adapted and built, not a game-running claim.

## Immediate engineering sequence

1. Audit and remove direct host-API dependencies from shared emulator code.
2. Define portable interfaces for display, audio, input, storage, timing and
   lifecycle, with the current Windows implementation retained as one backend.
3. Keep the Linux diagnostic build independent of Windows-only UI code.
4. Add independent CI cross-compilation jobs only when the required toolchains
   and dependencies are available.
5. Bring up ARM64 desktop targets before mobile and console targets.
6. Treat Android/iOS and each console as separate platform ports with their own
   tests, artifacts and release status.

## Current verified scope

This document records intended targets and engineering boundaries only. It does
not certify that any of the planned ports compile, boot, render, load XEX files,
or execute Xbox 360 games. Those claims require target-specific CI or hardware
test evidence.
