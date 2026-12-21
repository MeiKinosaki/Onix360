# Onix360 GameSession probe

`Onix360-Game-Probe` is a bounded diagnostic launcher for a user-supplied Xbox 360
XEX or supported container. It uses the same `GameSession` launch path as the
emulator session, including guest thread setup, kernel runtime, Xenon instruction
batches and Xenos command-ring processing.

## Usage

```text
Onix360-Game-Probe <game.xex|game.iso|package> [frames] [framebuffer.ppm]
```

- `frames` defaults to 300 and is bounded to 100,000.
- Each frontend frame runs at most four guest batches of 20,000 instructions.
- The optional PPM file contains the software framebuffer after the bounded run.
- The probe prints launch errors, guest instruction count, final PC, session status,
  GPU present count and framebuffer dimensions.

## Interpretation

A successful launch and nonzero instruction count prove only that this XEX passed
the current loader/bootstrap path and executed some instructions. They do not prove
that the title reached gameplay, rendered correct native Xenos graphics, produced
audio, or is playable.

The software framebuffer and PM4 handling are still incomplete relative to the
Xbox 360 Xenos GPU. XEX signature verification and the Xbox kernel/XAM export set
also remain incomplete. Unknown imports fail closed. Record each real title's
result separately; do not label it compatible from a successful probe alone.
