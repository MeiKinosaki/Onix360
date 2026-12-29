# Original Xbox XBE compatibility track

This track is deliberately isolated from the Xbox 360 Xenon/XEX runtime. An XBE is an original Xbox executable (x86/DirectX 8-era NV2A platform); it is not a XEX and must never be passed to the Xenon loader or PowerPC guest CPU.

## Parallel workstreams

| Track | Existing work | Boundary |
|---|---|---|
| Xbased-inspired dashboard | PR #50 | Show XBE as a distinct platform/type; do not enable Launch until runtime reports support. |
| Xbox 360 XEX loading | PR #49 | Keep XEX parsing, decryption, decompression, PE mapping and Xenon startup independent. |
| Xenos GPU | PR #49 | Xbox 360 GPU only; do not reuse as NV2A implementation. |
| Xbox 360 kernel/XAM | Existing kernel runtime | Xbox 360 exports and ABI only; do not treat as original Xbox kernel support. |
| Original Xbox XBE | This branch | New x86 guest, original Xbox memory map, MCPX/NV2A devices, and original Xbox kernel/HLE. |

## Milestones and acceptance gates

1. **Format identification (this change):** recognize the XBEH little-endian signature and reject undersized input. This is identification only.
2. **Header and certificate parser (partial):** parse the common certificate fields (size, timestamp, title ID/name, media, region, ratings, disc and version); validate the certificate range and its placement at `BaseAddress + HeaderSize`; require the section-header table immediately after the certificate; validate image/file bounds and decode the entry point using the documented Debug/Retail/Beta XOR keys, accepting only an address inside the image. Extended certificate bytes are range-checked but not decoded. Section records now expose flags, virtual/raw ranges, name VA, reference counters and the stored 20-byte SHA-1 digest. The digest is captured but not yet recomputed/verified; section-name VA resolution, signature verification, library versions and imports remain outstanding.
3. **Image mapper:** map sections with original Xbox base-address semantics, section flags, read-only protections, and zero-fill rules.
4. **x86 guest CPU:** implement the original Xbox-supported x86 instruction subset, flags, exceptions, segmentation/paging behavior, and deterministic tests.
5. **Memory and hardware:** original Xbox RAM/virtual-memory map, MCPX southbridge, interrupts/timers, audio, input, and NV2A GPU. No Xenos reuse.
6. **Kernel/HLE:** original Xbox kernel exports, object/thread/event semantics, filesystem, launch services, and title-specific compatibility shims.
7. **Boot and gameplay validation:** homebrew boot first, then a documented compatibility suite. A parser test or successful image mapping is not a game boot.

## Safety and compatibility rules

- Never dispatch .xbe to XexImageLoader, GameSession's Xenon startup path, or the Xbox 360 kernel runtime.
- UI detection is not launch support. The launch action remains disabled until the original Xbox runtime reports a validated capability.
- Report XBE identification, header/certificate parsing, image mapping, CPU execution, kernel services, boot, and gameplay as separate metrics.
- The certificate parser reads common metadata only. It does not verify the 256-byte XBE digital signature or certify retail/debug authenticity.
- No game is considered compatible without repeatable boot and gameplay evidence.
- Keep the product version at v0.1b until the repository's normal acceptance gates are met; this parallel branch does not promote a version.
