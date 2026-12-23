# PowerPC reservation coherence across CPU and device writes

## Current behavior

The interpreter models `LWARX`/`LDARX` and `STWCX.`/`STDCX.` with a 32-byte reservation granule. Successful CPU-interpreter stores invalidate a reservation when their effective-address range overlaps that granule. Failed stores do not invalidate it.

This is not yet a machine-wide coherence model. Xenos PM4 memory-write paths are connected to callbacks in `XenonCore`; those callbacks resolve the GPU-visible guest address/alias and write directly to `PhysicalMemory::write_u32_be`. The interpreter's local store wrapper is therefore bypassed by those device writes.

There is also an address-domain mismatch to solve: the CPU reservation currently records an effective address, while the GPU callback writes a resolved physical address. Comparing those values directly would be incorrect for translated or aliased memory.

## Required design before implementation

Use physical 32-byte reservation-granule identity and per-granule write generations, not the existing global `PhysicalMemory::write_generation()` as a direct reservation token.

A global generation would make an unrelated write anywhere in RAM invalidate every reservation. That is needlessly broad, obscures the architectural granule, and makes unrelated GPU activity cause false store-conditional failures.

The implementation should provide the following:

1. On successful `LWARX`/`LDARX`, retain the effective address for the architectural exact-address check and capture the translated physical granule identity plus its generation.
2. On `STWCX.`/`STDCX.`, preserve the existing alignment and effective-address checks, then verify that the current translation still identifies the reserved physical granule and that its generation has not changed.
3. Every successful physical write path—including CPU bus writes, Xenos PM4 memory writes, event writes, scratch writebacks, and future DMA/device agents—must advance generations for every touched 32-byte physical granule.
4. Failed or zero-length writes must not advance any granule generation. Range validation must finish before publication so a rejected multi-DWORD DMA write cannot partially change memory or reservation metadata.
5. Snapshot restore must invalidate stale reservation tokens or restore coherent generation metadata transactionally. A token captured before RAM replacement must never validate against unrelated restored contents.
6. Effective-to-physical translation failure must fail closed for reservation capture/validation; never compare an effective address to a physical address as a fallback.

## Tests required

- CPU store to the same physical granule invalidates; a different granule does not.
- Xenos PM4 memory write and event/scratch writeback to the reserved physical granule invalidate.
- The same DMA writes through an alias or a translated mapping invalidate the same physical reservation.
- A failed or out-of-range DMA write leaves both RAM and reservation generation unchanged.
- A DMA write in a different physical granule preserves the reservation.
- Snapshot restore cannot accidentally preserve a stale reservation token.
- Multi-page/translated writes update all touched granules exactly once or with equivalent monotonic semantics.

## Acceptance boundary

This document is an implementation design record, not executable functionality. Until the physical-granule generation path and the tests above are implemented, integrated, built, and run, external DMA/device reservation coherence remains **not implemented / not validated**. No compatibility or formal acceptance credit is awarded by this design note.


## Foundational physical-memory tracking added

- `PhysicalMemory` now allocates one generation token per physical 32-byte granule.
- Successful byte writes, big-endian DWORD/range writes, and privileged backing writes advance every touched granule.
- Failed and zero-length writes leave the per-granule tokens unchanged.
- Snapshot restore and snapshot-state publication advance all live granule tokens, preventing a pre-restore token from silently validating against replaced RAM contents.
- The public `reservation_generation(physical_address)` query returns no token for an out-of-range address.

This is now implemented at the physical-memory layer. The CPU interpreter does **not yet capture/compare these physical tokens** during LWARX/LDARX and STWCX./STDCX.; consequently the machine-wide CPU/DMA reservation-coherence feature remains incomplete. Per-granule storage cost is one 64-bit counter per 32 bytes of RAM (approximately 3.125% of RAM capacity before allocator overhead). Tests were added but remain uncompiled/unexecuted until CI evidence exists.
