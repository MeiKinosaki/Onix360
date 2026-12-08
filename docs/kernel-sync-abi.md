# Xbox 360 kernel synchronization ABI notes

This document records the guest-facing ABI evidence needed before registering
the synchronization exports in `KernelRuntime`. It is a research/implementation
specification, not a claim that these imports are callable today.

## Export ordinals

The Xbox 360 ordinal list and the local metadata agree on:

| Ordinal | Export |
|---:|---|
| 0x70 | `KeInitializeEvent` |
| 0x74 | `KeInitializeSemaphore` |
| 0x88 | `KeReleaseSemaphore` |
| 0x8F | `KeResetEvent` |
| 0x9D | `KeSetEvent` |
| 0xB0 | `KeWaitForSingleObject` |

The ordinal catalog is a cross-check only; it does not establish support for
any export implementation.

## Guest structures

The Xenia public kernel definitions describe a 16-byte
`X_DISPATCH_HEADER`:

| Offset | Size | Field |
|---:|---:|---|
| 0x00 | 4 | type / dispatch-header flags |
| 0x04 | 4 | signal_state (big-endian u32) |
| 0x08 | 4 | wait_list_flink (big-endian u32) |
| 0x0C | 4 | wait_list_blink (big-endian u32) |

`X_KEVENT` consists of this header (size 0x10). The observed event type
values are 0 for notification/manual-reset and 1 for synchronization/auto-reset.
The initial state is represented by nonzero/zero `signal_state`.

`X_KSEMAPHORE` consists of the same 0x10-byte header followed by a
big-endian 32-bit `limit` at offset 0x10 (total size 0x14). The initial
semaphore count is stored in `signal_state`.

These layouts are guest big-endian data. They must be read and written through
the guest address-space translation layer, not by casting guest addresses to
host pointers. The Xenia implementation uses the wait-list header fields to
stash its native-object signature/handle; Onix360 must define and validate its
own guest-object identity convention rather than copy host pointers.

## Observed call signatures (PowerPC guest ABI)

The Xenia shims expose the following argument order, in guest GPRs:

| Export | Arguments |
|---|---|
| `KeInitializeEvent` | r3=event pointer, r4=event type, r5=initial state |
| `KeInitializeSemaphore` | r3=semaphore pointer, r4=initial count, r5=limit |
| `KeReleaseSemaphore` | r3=semaphore pointer, r4=increment, r5=adjustment, r6=wait |
| `KeResetEvent` | r3=event pointer |
| `KeSetEvent` | r3=event pointer, r4=increment, r5=wait |
| `KeWaitForSingleObject` | r3=object pointer, r4=wait reason, r5=processor mode, r6=alertable, r7=optional 64-bit timeout pointer |

The observed shim returns the previous signal/count state for set/release/reset
operations. Exact return/status behavior and scheduling semantics must still
be validated against independent known-answer tests before claiming ABI
compatibility. In particular, timeout conversion, alertable waits, wait
reasons, priority increments, and the `wait` parameter are not implemented by
the current deterministic synchronization model.

## Current Onix360 boundary

Onix360 currently has host-side deterministic event and semaphore objects keyed
by emulator-internal IDs, plus cooperative guest-thread wait/wake bookkeeping.
That is not yet equivalent to the guest ABI above: the runtime has no validated
guest-address-to-object registry for these kernel structures, no complete
timeout/alertable-wait behavior, and no registered handlers for these six
exports. The metadata entries therefore remain non-callable.

## References

* [Xenia Xbox 360 ordinal list](https://github.com/exjam/xbox360-emu/blob/master/docs/kernel/ordinals/xboxkrnl.ord)
* [Xenia xboxkrnl export shims](https://github.com/xenia-project/xenia/blob/master/src/xenia/kernel/xboxkrnl/xboxkrnl_threading.cc)
* [Xenia dispatch header and object definitions](https://github.com/xenia-project/xenia/blob/master/src/xenia/kernel/xobject.h)
* [Xenia event structure](https://github.com/xenia-project/xenia/blob/master/src/xenia/kernel/xevent.h)
* [Xenia semaphore structure](https://github.com/xenia-project/xenia/blob/master/src/xenia/kernel/xsemaphore.h)
