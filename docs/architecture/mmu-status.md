# Onix360 MMU status

## Implemented experimental model

The repository contains an opt-in 32-bit PowerPC OEA hashed-page-table model:

- SDR1 HTABORG/HTABMASK decoding and table-size/alignment validation.
- Supervisor `mtspr`/`mfspr` SDR1 integration with the opt-in OEA bus: failed configuration leaves the CPU register unchanged, and successful configuration flushes the hashed-translation cache.
- Eight-entry PTEGs, big-endian PTE0/PTE1, primary and secondary hash lookup.
- VSID/API matching, 4 KiB page offsets, PP permissions and R/C updates.
- Segment T (direct-store), Ks/Kp and N handling in the memory-bus adapter.
- Cross-page accesses when the translated physical pages are contiguous.
- Synthetic tests and an explicit XenonCore opt-in configuration path.
- End-to-end synthetic coverage now executes guest `mtspr SDR1` through the interpreter's real `AddressSpaceMemoryBus` callback, checks translation-cache invalidation, and verifies malformed guest values preserve the previous mapping.

This is a generic PowerPC OEA compatibility model. The SDR1 instruction path is deliberately opt-in and must not be treated as an Xbox 360 Xenon hardware implementation; public Xenon research describes a console-specific hypervisor MMU instead.

## Guest address-space windows

Physical alias reads, writes and instruction fetches split transfers at 512 MiB window boundaries and restart at physical offset zero. A lightweight regression checks the boundary chunk sizes without allocating a 512 MiB RAM image.

A separate classifier now models the software-visible 32-bit guest address windows used by Xenia: 4 KiB/64 KiB virtual ranges, XEX image ranges (including the encrypted window), and physical aliases using 64 KiB, 16 MiB and 4 KiB windows. This is a guest mapping policy reference; it does not replace the Xenon hypervisor page table.
The adjacent region boundaries and the 512 MiB physical-alias window size are now named constants shared by the classifier and transfer splitter; regression checks exercise each transition exactly at the boundary.

## Xbox 360-specific gap

The Xenon is a 64-bit PowerPC processor that executes Xbox 360 software in 32-bit mode. Public Xbox 360 architecture research describes a console-specific hypervisor MMU and a 64-bit physical-address representation whose upper half carries encryption/integrity flags. The hypervisor maintains its own private page table and executable-page permissions.

Therefore the OEA SDR1/HTAB implementation above must remain labelled experimental and must not be counted as a complete Xenon hardware MMU. The production Xenon path still needs evidence-based implementation of:

1. The console-specific page-table entry and walk format.
2. Effective-to-physical translation and upper 32-bit cryptographic flags.
3. Hypervisor-owned page permissions and executable-page state.
4. L2 encryption/hash behavior and the boundaries between CPU, GPU and DMA memory access.
5. Validation against documented Xenon behavior or trusted hardware traces.

## References

- Xenia CPU notes: Xenon is a 64-bit PowerPC processor running in 32-bit mode: https://github.com/xenia-project/xenia/blob/master/docs/cpu.md
- Xbox 360 architecture research, secure communication and hypervisor MMU: https://blink.copetti.org/writings/consoles/xbox-360/anti-piracy-and-homebrew/
- PowerPC Programming Environments Manual, SDR1 and 32-bit OEA hashed page tables: https://bitsavers.trailing-edge.com/components/motorola/PowerPC/2001_MPCFPE32B_PowerPC_Programming_Environments_Manual_Rev_2.pdf
