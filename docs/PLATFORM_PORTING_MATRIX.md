# Onix360 platform-porting matrix

This document tracks ports of the **Xbox 360 emulator itself**. It does not add
other console emulators to Onix360. The PlayStation 2 is not a target for this
project.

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
| Windows ARM64 | ARM64 | CI cross-build job added with MSVC ARM64 target; pending workflow validation and runtime testing |
| Linux ARM64 | AArch64 | CI cross-build job added with GNU AArch64 cross-toolchain; pending workflow validation and runtime testing |
| Android | ARM64 / NDK | Planned; requires Android lifecycle, input, audio, storage and graphics integration |
| iOS / iPadOS | ARM64 / Apple toolchain | Planned; requires Apple platform integration and signing/distribution workflow |
| PlayStation 3 | Cell / PPU, RSX, PSL1GHT | Initial PPU diagnostic ELF target added; core and RSX frontend not integrated; CI build pending |
| PlayStation 4 | x86-64 AMD Jaguar, Orbis OS, PS4 homebrew toolchain | Experimental research target only; no port claimed |
| PlayStation 5 | x86-64 AMD Zen 2, PS5 system software, PS5 homebrew environment | Experimental research target only; no port claimed |

## Shared-core boundaries

Keep Xbox 360 emulation logic independent from host operating-system APIs:

- Xenon CPU interpreter/JIT and guest memory model;
- Xbox 360 kernel, XEX and guest services;
- Xenos command processing, shader translation and guest resource formats;
- audio mixing and guest audio decoding;
- controller-independent guest input state;
- save-state serialization and game metadata.
- bounded host-memory allocation, cache budgets, resource reuse and low-memory recovery.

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

### PlayStation 5

The PS5 target is a separate and substantially more constrained homebrew port.
It requires a legally and technically available PS5 development environment,
a PS5-compatible application entry point, graphics presentation, controller
input, audio, storage, threading, and lifecycle adapters. The shared emulator
core must be audited against the target compiler/runtime, system interfaces,
memory model, and GPU APIs. The PS5's AMD Zen 2 CPU and RDNA 2-class GPU are
not equivalent to the Xbox 360 Xenon and Xenos; x86-64 compatibility alone
does not make a desktop build executable on PS5.

No PS5 build job, SDK integration, runnable package, or console execution is
claimed. The first milestone is to establish a reproducible, authorized PS5
homebrew toolchain and validate it with a minimal application. Only after that
should a dedicated CMake toolchain, platform entry point, host adapters, and
target-specific tests be introduced. A booting homebrew application would not
prove XEX loading or commercial Xbox 360 game compatibility.

### PlayStation 4

The PS4 target is a separate homebrew port, not a native Xbox 360 compatibility
layer. It would require a reproducible PS4 homebrew toolchain (for example, an
OpenOrbis-based build where legally and technically appropriate), an Orbis
application entry point, graphics presentation for the PS4 GPU, controller
input, audio, filesystem/storage, threading, and application lifecycle
adapters. The shared emulator core must be audited for the PS4 toolchain's
compiler, C++ runtime, available system interfaces, memory limits, and GPU
capabilities. The PS4's AMD Jaguar CPU and GPU are not equivalent to the Xbox
360 Xenon and Xenos; hardware similarity does not imply compatibility or
adequate performance.

No PS4 build job or runnable package is claimed at this stage. The first
milestone is to validate the toolchain independently with a minimal homebrew
hello-world application, then introduce a dedicated CMake toolchain and
platform entry point before attempting to compile Onix360. A successful
homebrew boot would not imply that Xbox 360 XEX files or commercial games run.

## Immediate engineering sequence

1. Audit and remove direct host-API dependencies from shared emulator code.
2. Define portable interfaces for display, audio, input, storage, timing and
   lifecycle, with the current Windows implementation retained as one backend.
3. Keep the Linux diagnostic build independent of Windows-only UI code.
4. Add independent CI cross-compilation jobs only when the required toolchains
   and dependencies are available.
5. Bring up ARM64 desktop targets before mobile and console targets.
6. Treat Android/iOS, PS3, PS4 and PS5 as separate platform ports with their own
   tests, artifacts and release status.


## ARM64 CI work in progress

The development branch now contains separate GitHub Actions jobs for Linux AArch64 cross-compilation and Windows ARM64 compilation with the MSVC ARM64 target. These jobs package their outputs independently and do not replace the existing Windows/Linux x64 jobs. The workflow additions are not yet verified: until GitHub Actions completes successfully, neither ARM64 package is considered built. Cross-compilation also does not replace native-device runtime testing.

The current Windows desktop UI uses Win32, GDI+, and XInput. These APIs are available in Windows ARM64 SDK builds, but successful compilation and actual device/input/audio operation still need CI and hardware evidence. Linux ARM64 currently follows the portable diagnostic path; a native Linux desktop UI, audio device backend, and controller backend remain separate integration work.

## PS3 port blockers

An isolated PS3 PPU bootstrap now exists under `platform/ps3/`. It compiles `platform/ps3/src/main.c` with the open-source PS3 PPU toolchain and checks that the output is a 64-bit PowerPC ELF. A GitHub Actions job uses the `ghcr.io/02900/ps3-toolchain` container to build and upload this diagnostic ELF. This is a toolchain/entry-point milestone only: the PPU bootstrap does not yet link the Onix360 C++ emulator core, produce a SELF/PKG, or provide RSX presentation, controller, audio, storage, or lifecycle adapters. CI success must be observed before calling the artifact built; no physical-console boot is claimed. The next stages are a proper PSL1GHT application target and SELF packaging, then PS3 host adapters, followed by a carefully scoped shared-core port.

## Current verified scope

This document records intended targets and engineering boundaries only. It does
not certify that any of the planned ports compile, boot, render, load XEX files,
or execute Xbox 360 games. Those claims require target-specific CI or hardware
test evidence.

## PS4 port blockers

The current repository has no PS4/Orbis SDK integration, no validated OpenOrbis
toolchain configuration, no PS4 application entry point, and no PS4 graphics,
controller, audio, storage, or lifecycle adapters. No PS4 CI job is added:
first establish and document a reproducible homebrew toolchain and compile a
minimal PS4 application, then add Onix360-specific platform integration and
target tests. A generic x86-64 build is not a PS4 port, even though the PS4 CPU
uses the x86-64 instruction-set family.

## PS5 port blockers

The repository has no validated PS5 SDK/homebrew toolchain, PS5 application
entry point, or PS5-specific graphics, controller, audio, storage, and
lifecycle adapters. No PS5 CI job is added because a generic x86-64 build
cannot validate PS5 compatibility. The first milestone is a reproducible,
authorized toolchain and a minimal PS5 homebrew application; Onix360 integration
and target-specific tests come afterward.
