# Kernel export catalog (reference metadata)

This document mirrors the exact metadata subset currently compiled in
`include/onix360/kernel/xbox360_export_metadata.hpp`. It records names,
ordinals and kinds only. It is **not** an implementation of the corresponding
kernel routines and does not assign guest addresses.

The entries are partial subsets. The synchronization ordinals (0x70, 0x74, 0x88, 0x8F, 0x9D, 0xB0) are cross-checked against the Xbox 360 ordinal catalog in [exjam/xbox360-emu](https://github.com/exjam/xbox360-emu/blob/master/docs/kernel/ordinals/xboxkrnl.ord). The other listed entries are transcribed from Xenia's public export tables (`xboxkrnl_table.inc` and `xam_table.inc`, BSD-3-Clause project). These tables are useful for cross-checking import records, but do not prove every title or kernel revision uses an identical export table.

## xboxkrnl.exe

| Ordinal (hex) | Export | Kind |
|---:|---|---|
| 0001 | DbgBreakPoint | function |
| 0002 | DbgBreakPointWithStatus | function |
| 0003 | DbgPrint | function |
| 0004 | DbgPrompt | function |
| 0009 | ExAllocatePool | function |
| 000A | ExAllocatePoolWithTag | function |
| 000C | ExConsoleGameRegion | variable |
| 000D | ExCreateThread | function |
| 000F | ExFreePool | function |
| 0010 | ExGetXConfigSetting | function |
| 0070 | KeInitializeEvent | function |
| 0074 | KeInitializeSemaphore | function |
| 0088 | KeReleaseSemaphore | function |
| 008F | KeResetEvent | function |
| 009D | KeSetEvent | function |
| 00B0 | KeWaitForSingleObject | function |
| 0019 | ExTerminateThread | function |
| 001A | ExTerminateTitleProcess | function |
| 0054 | KeCancelTimer | function |
| 006F | KeInitializeDpc | function |
| 007B | KeInsertQueueDpc | function |
| 0092 | KeResumeThread | function |
| 00A6 | KeSetTimer | function |
| 00A9 | KeSuspendThread | function |
| 00AF | KeWaitForMultipleObjects | function |
| 00B9 | MmAllocatePhysicalMemory | function |
| 00BA | MmAllocatePhysicalMemoryEx | function |
| 00BD | MmFreePhysicalMemory | function |
| 00BE | MmGetPhysicalAddress | function |
| 00D2 | NtCreateFile | function |
| 00D9 | NtDeviceIoControlFile | function |
| 00E4 | NtQueryDirectoryFile | function |
| 00FF | NtWriteFile | function |
| 0197 | XexGetProcedureAddress | function |
| 0198 | XexLoadExecutable | function |
| 0199 | XexLoadImage | function |
| 01D3 | VdSetDisplayMode | function |
| 01E6 | XInputdReadState | function |
| 01F5 | XAudioSubmitRenderDriverFrame | function |
| 0225 | XMAInitializeContext | function |

## xam.xex

| Ordinal (hex) | Export | Kind |
|---:|---|---|
| 0001 | NetDll_WSAStartup | function |
| 0002 | NetDll_WSACleanup | function |
| 0003 | NetDll_socket | function |
| 0004 | NetDll_closesocket | function |
| 0005 | NetDll_shutdown | function |
| 0006 | NetDll_ioctlsocket | function |
| 0191 | XamInputGetState | function |

## Resolution contract

* Function exports must resolve to guest-callable trampoline addresses. A host
  function pointer is never a valid guest address.
* Variable exports must resolve to allocated guest storage containing the
  expected guest data structure. Treating a variable as a callable thunk is
  incorrect.
* Unknown ordinals, unsupported libraries, duplicate metadata and unresolved
  function implementations must fail closed. Do not synthesize addresses.
* A metadata entry does not imply that its implementation exists.
* The compiled catalog currently contains 63 metadata entries across xboxkrnl.exe and xam.xex. It remains a partial list; do not infer support for other exports from a matching library name or nearby ordinal.

The synchronization entries above are metadata only: their guest object layouts, wait semantics, timeout handling, and callable handlers are not yet implemented or registered. Do not report them as supported imports. The current Onix360 resolver supports only explicitly registered exports and
does not yet provide a complete function-trampoline registry or
variable-storage allocator. Consequently this catalog is preparatory and must
not be described as complete kernel import support.

## RSA trust boundary

XEX security metadata contains a 256-byte signature, but signature verification
is meaningful only with the correct, independently sourced public key and the
exact signed byte range / padding rules for the target XEX security format.
No guessed modulus, development key, or key copied from an unrelated title is
accepted as a trust anchor. Until an authoritative public key and independent
known-answer vectors are checked in, retail signature verification remains
unsupported and the validated-loader path must reject signed images that
require that verification.

## References

* Xbox 360 kernel ordinal catalog (exjam/xbox360-emu):
  https://github.com/exjam/xbox360-emu/blob/master/docs/kernel/ordinals/xboxkrnl.ord

* Xenia xboxkrnl export table:
  https://github.com/xenia-project/xenia/blob/master/src/xenia/kernel/xboxkrnl/xboxkrnl_table.inc
* Xenia xam export table:
  https://github.com/xenia-project/xenia/blob/master/src/xenia/kernel/xam/xam_table.inc
* Xenia kernel export registration and variable mappings:
  https://github.com/xenia-project/xenia/blob/master/src/xenia/kernel/xboxkrnl/xboxkrnl_module.cc
* Xenia kernel shim model:
  https://github.com/xenia-project/xenia/blob/master/docs/kernel.md
