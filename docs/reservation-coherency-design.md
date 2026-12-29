# PowerPC reservation coherence across CPU and device writes

## Current behavior

The interpreter models `LWARX`/`LDARX` and `STWCX.`/`STDCX.` with a 32-byte reservation granule. Successful CPU-interpreter stores invalidate a reservation when their effective-address range overlaps that granule. When the memory bus provides physical reservation tokens, LWARX/LDARX also capture the translated physical address and its 32-byte generation; STWCX./STDCX. require the same effective address, physical granule, and unchanged generation. Failed stores do not invalidate it.

This is not yet a machine-wide coherence model. Xenos PM4 memory-write paths are connected to callbacks in `XenonCore`; those callbacks resolve the GPU-visible guest address/alias and write directly to `PhysicalMemory::write_u32_be`. The interpreter's local store wrapper is therefore bypassed by those device writes.

The address-domain mismatch is now handled by a reservation-generation callback on `MemoryAccess`. XenonCore resolves untranslated aliases or uses the configured address-space/hashed-page-table translator before querying the physical-memory generation. Effective and physical addresses are retained separately; they are never compared as if they belonged to the same address domain.

## Remaining integration and validation work

Use physical 32-byte reservation-granule identity and per-granule write generations, not the existing global `PhysicalMemory::write_generation()` as a direct reservation token.

A global generation would make an unrelated write anywhere in RAM invalidate every reservation. That is needlessly broad, obscures the architectural granule, and makes unrelated GPU activity cause false store-conditional failures.

The implementation should provide the following:

1. **Implemented:** On successful `LWARX`/`LDARX`, retain the effective address and capture the translated physical address plus its generation when the bus callback is available.
2. **Implemented:** `STWCX.`/`STDCX.` preserve alignment and exact effective-address checks, then compare physical granule identity and generation. A missing/failed physical token query fails the conditional store closed.
3. **Foundational path implemented:** successful `PhysicalMemory` writes advance every touched physical 32-byte granule, including the existing Xenos PM4 and writeback paths that call those write APIs.
4. **Implemented at RAM layer:** failed or zero-length writes do not advance tokens; snapshot restore/publication invalidates old tokens.
5. **Implemented test coverage (authored, not executed):** XenonCore integration tests inspect physical reservation tokens before and after native PM4_MEM_WRITE and PM4_EVENT_WRITE_SHD. A contiguous PM4_MEM_WRITE crossing a 32-byte boundary checks that both touched tokens advance exactly once. End-to-end CPU/GPU tests exercise LWARX → PM4_MEM_WRITE → STWCX through both direct physical addressing and a non-contiguous hashed-page-table mapping; a separate test confirms that an unrelated adjacent 32-byte granule write does not spuriously invalidate the reservation. A separate alias-to-physical CPU reservation regression is also present.
6. **Implemented:** enabled CP scratch-register writes (SCRATCH_REG0–7) now mirror the selected DWORD to SCRATCH_ADDR plus the register slot offset through XenonCore's tracked physical-writeback callback. The register indices and mask/base behavior are cross-checked against Xenia's Xenos register table and command-processor implementation. An integration test checks the SCRATCH0 big-endian RAM write and one-step reservation-token advance; CI validation is pending.
7. **Implemented test coverage (authored, not executed):** CPU LWARX → SCRATCH0 physical writeback → STWCX end-to-end regression verifies that the GPU write invalidates the CPU reservation and the failed conditional store preserves the GPU value.
8. **Implemented test coverage (authored, not executed):** cross-page byte-range and big-endian DWORD writes are rejected before modifying the first page when the second page denies writes; tests compare bytes, write generation, and both reservation tokens before/after failure.
9. **Remaining:** review whether concurrent host/device access requires synchronization beyond the current preflight-and-commit semantics; the new tests cover failure atomicity, not thread-level atomic visibility.

## Tests required

- CPU store to the same physical granule invalidates; a different granule does not.
- Xenos PM4_MEM_WRITE, PM4_EVENT_WRITE_SHD, and enabled CP scratch-register writebacks invalidate the touched physical reservation granule.
- A contiguous PM4_MEM_WRITE crossing a 32-byte boundary advances both touched granule tokens.
- The same DMA writes through an alias or a translated mapping invalidate the same physical reservation.
- A write to a different physical 32-byte granule preserves the reservation, including under hashed-page-table translation.
- A failed or out-of-range DMA write leaves both RAM and reservation generation unchanged.
- A range DMA spanning three pages, with write permission removed only from the final page, is rejected without changing any prefix bytes, the global write counter, or reservation tokens on the touched pages.
- A DMA write in a different physical granule preserves the reservation.
- Snapshot restore cannot accidentally preserve a stale reservation token.
- Multi-page/translated writes update all touched granules exactly once or with equivalent monotonic semantics.

## Acceptance boundary

CPU reservation capture/validation, XenonCore translation wiring, and native Xenos PM4 writeback paths are present in code. Integration regressions cover PM4_MEM_WRITE, PM4_EVENT_WRITE_SHD, cross-granule DMA, direct-alias reservations, and hashed-page-table LWARX → GPU write → STWCX behavior including an unrelated-granule positive control. Enabled scratch-register memory writeback is now implemented through the tracked physical callback, with an integration test authored. CI is pending for that implementation; older Linux CI runs exposed failures in XenonCore memory integration, Xenos command processing, and PowerPC interpreter tests, so no complete validation or compatibility credit is awarded. The CPU store-conditional scratch-writeback and cross-page failure-atomicity regressions are now authored; thread-level atomic visibility still requires a separate concurrency design.


## Foundational physical-memory tracking added

- `PhysicalMemory` now allocates a compact generation token per physical 32-byte granule (16-bit local counter paired with a 64-bit 4-KiB page epoch).
- Successful byte writes, big-endian DWORD/range writes, and privileged backing writes advance every touched granule.
- Failed and zero-length writes leave the per-granule tokens unchanged.
- Snapshot restore and snapshot-state publication advance all live granule tokens, preventing a pre-restore token from silently validating against replaced RAM contents.
- The public `reservation_generation(physical_address)` query returns no token for an out-of-range address.

This is implemented at the physical-memory layer and connected to CPU LWARX/LDARX and STWCX./STDCX. through the bus callback. XenonCore resolves direct aliases and configured MMU translations before querying tokens. Tests now cover token capture, external-generation change, and physical-granule identity change in the interpreter; they are authored but remain uncompiled/unexecuted. Metadata was compacted to a 16-bit counter per 32-byte granule plus one 64-bit epoch per 4-KiB page. This costs approximately 6.45% of RAM capacity before allocator overhead (rather than 25% for the original 64-bit-per-granule design). A local-counter wrap advances the page epoch and resets that page's local counters, so stale tokens cannot silently become valid again.


## Host-thread ownership and atomicity boundary

The current XenonCore execution path is serialized: `step()` polls a pending Xenos WAIT_REG_MEM condition and processes the command ring inline, while CPU MMIO writes can synchronously invoke that same ring-buffer path. The command-buffer entry point also executes the GPU stream directly through the owning XenonCore object. This establishes ordered CPU/device effects on the machine execution thread; it is not evidence of a parallel GPU worker or a thread-safe RAM implementation.

`PhysicalMemory` therefore has an explicit single-owner contract. Callers must serialize reads, writes, permission changes, snapshot capture/restore/publication, and reservation-token queries for a given object. Whole-range validation prevents partial changes on rejected operations, but a successful multi-byte copy is not guaranteed to be indivisible to a concurrently executing host thread. Adding a mutex only around individual RAM methods would not automatically make multi-call CPU reservation sequences, snapshot publication, or callback-driven GPU operations transactional; synchronization must be designed at the machine ownership/scheduling boundary.

**Implemented now:** source-level ownership contracts in `physical_memory.hpp` and `xenon_core.hpp`, consistent with the synchronous execution path.

**Snapshot lifecycle boundary:** `XenonCore::capture_snapshot()` and `restore_snapshot()` are machine-wide read/publication transactions. Callers must quiesce execution and serialize access to the complete `XenonCore` + `PhysicalMemory` pair for the full operation, including interrupt callbacks, GPU submission, and RAM mutation. Staging validation prevents malformed snapshots from partially publishing state; it does not provide host-thread synchronization. The public API currently has no internal scheduler lock or concurrent-snapshot guarantee.

**Failure-reporting capture API:** `capture_snapshot(Snapshot&, const PhysicalMemory&)` stages CPU, RAM, address-space, HTAB, GPU, and optional kernel state in a temporary object. It returns `false` if a component capture/allocation fails and only move-publishes the destination after the complete capture succeeds. This avoids exposing a partially populated destination; it does not make capture concurrent-safe and still requires the machine/RAM quiescence contract.



**Additional serialized-path regression (authored, not executed):** a XenonCore test places a PM4 NOP packet in guest RAM, configures the Xenos ring, then executes a PowerPC `stw` to `CP_RB_WPTR`. The assertion checks that the CPU instruction's MMIO callback processes the ring inline and advances the GPU read pointer before `step()` returns. This verifies deterministic same-thread dispatch ordering only; it is not a concurrent stress test and does not establish thread safety.

**Still required before parallel execution:** define one synchronization/ownership policy for the complete XenonCore + PhysicalMemory pair; cover CPU instruction execution, GPU command submission, interrupts, snapshot operations, and front-end calls; then add deterministic multithreaded stress tests and run them under a race detector where supported. No concurrent-access safety is claimed.

**Snapshot topology validation:** machine restore now rejects a checkpoint when its optional kernel-runtime state does not match whether the destination XenonCore has an attached KernelRuntime. This prevents a kernel-less checkpoint from replacing CPU/RAM/GPU state while silently retaining scheduler and handle state from another timeline. A regression test checks that the rejection leaves the destination CPU and RAM unchanged. The test is authored but has not been compiled or executed.

The topology regression now covers both directions: a kernel-less checkpoint is rejected by a destination with an attached runtime, and a checkpoint containing scheduler/handle state is rejected by a detached destination. Both checks assert that CPU and RAM remain unchanged. These tests are authored only; compilation and execution remain pending.


**GPU interrupt snapshot reconciliation:** machine restore installs the saved CPU context and GPU interrupt-latch state together. When the restored GPU source is enabled and pending, XenonCore reasserts the CPU external-interrupt latch; when the saved GPU line is quiet, a pending request from the discarded live timeline must not leak into the restored machine. Regression coverage now checks both asserted and quiet restore paths, including CP source-status clearing. These tests are authored but have not been compiled or executed.


**GPU snapshot allocation atomicity:** `XenosCommandProcessor::restore_snapshot()` now stages the framebuffer, register bank, and retained draw submission before publishing any live state. The commit phase uses swaps and scalar assignments, then reconciles the interrupt callback after the saved GPU state is installed. This closes the prior partial-publication window where framebuffer restoration could succeed before a later register/draw vector copy failed. A malformed indexed-draw regression also verifies that rejected GPU snapshots leave live registers and draw state unchanged. The regression is authored but has not been compiled or executed.


**Xenos ring checkpoint continuity:** the ring base/control and RPTR/WPTR registers are part of the saved CP register bank, while the blocked `WAIT_REG_MEM` condition is represented by `wait_pending`. A regression now checkpoints an unmatched ring WAIT, mutates the live ring configuration, restores the checkpoint, then satisfies the guest-memory condition and verifies that the original packet resumes and advances RPTR. This checks state continuity at the command-processor boundary; it does not establish full hardware timing or ring-buffer compatibility. The test is authored but has not been compiled or executed.


**Xenos ring cursor validation on restore:** when a ring base is configured, snapshot restoration now rejects RPTR or WPTR values outside the capacity decoded from CP_RB_CNTL. The zero-base initialization state remains accepted. A regression supplies an out-of-range RPTR and verifies rejection leaves the destination ring base and both cursors unchanged. This is defensive state validation based on the implementation's ring-size decoder; hardware-specific reserved-bit behavior and complete ring compatibility remain unverified. The regression is authored, not yet compiled or executed.


**Ring partial-progress recovery:** a regression now places a valid `EVENT_WRITE_SHD` before a malformed packet in the same ring service pass. It verifies that the first event commits once and RPTR advances to the malformed packet, then repairs the guest ring tail and verifies processing resumes at that RPTR without replaying the event. This covers ordered partial progress and retry behavior for the current synchronous ring consumer; it is not a proof of hardware-level fault recovery semantics. The test is authored but not yet compiled or executed.


**Indirect-buffer fetch retry from the ring:** a regression configures a ring packet that references an indirect buffer, injects a transient guest-memory read failure partway through staging, and verifies RPTR remains on the indirect-buffer packet. A second service pass succeeds after the transient fault is removed and advances RPTR. Since the implementation stages the entire indirect buffer before dispatch, a fetch failure in this phase occurs before its nested commands execute. This test does not cover failures after nested command execution has begun or prove replay safety for partial side effects. The test is authored but has not been compiled or executed.


### Indirect command-stream structural preflight

Each staged indirect-buffer level now performs a complete PM4 packet-boundary decode pass before dispatching any command from that level. A truncated or malformed trailing packet therefore rejects the level before earlier commands in that same staged stream can produce side effects (for example, an event write). A regression covers an EVENT_WRITE_SHD followed by a truncated packet and verifies that the event callback is never reached.

This is a structural preflight only. It does not guarantee rollback or replay safety for failures that occur during execution, including nested indirect-buffer failures or memory/resource operations that fail after dispatch has begun. Nested WAIT_REG_MEM remains rejected because resumable nested cursors are not persisted. Tests are added but have not been compiled or executed in this environment.

Nested INDIRECT_BUFFER descriptors encountered by this pass are also checked before dispatch: predicate state, two-DWORD payload shape, recursion ceiling, address alignment/range, and nonzero bounded count. This catches malformed child descriptors before earlier commands in the parent level can commit. The child stream contents and runtime failures during dispatch are not recursively preflighted by this check; those remain separate replay-safety work.

## Recursive Xenos indirect-buffer preflight

The command processor now performs a separate recursive preflight of the complete
indirect-buffer tree before dispatching commands from the current indirect buffer.
It stages and decodes each descendant stream, validates descriptor shape, address
alignment/range, nonzero DWORD count, recursion depth, and the aggregate DWORD
budget. A malformed descendant is therefore rejected before earlier commands in
its parent can commit side effects. Execution still performs its own reads and
dispatch; this preflight is structural and does not guarantee that later memory
operations or device-dependent command execution cannot fail. The double fetch
also assumes the guest command memory remains stable during this synchronous
preflight/dispatch interval.
