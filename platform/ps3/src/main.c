/*
 * Onix360 PS3 PPU bootstrap.
 *
 * This is deliberately a small PSL1GHT-compatible C entry point. It proves
 * that the PS3 PPU toolchain can compile an Onix360-owned executable image.
 * It does not initialize RSX, pad, audio, storage, or the Xbox 360 core.
 */
#include <stdio.h>

#define ONIX360_PS3_BOOTSTRAP_VERSION "0.1b"

int main(void)
{
    puts("Onix360 - PlayStation 3 PPU bootstrap");
    puts("Version: " ONIX360_PS3_BOOTSTRAP_VERSION);
    puts("Status: PPU diagnostic build; emulator core not connected.");
    return 0;
}
