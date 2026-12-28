# Initial PS3 PPU cross-build for the Onix360 homebrew bootstrap.
# This intentionally builds a diagnostic ELF only; it is not yet a packaged SELF.
PS3DEV ?= /usr/local/ps3dev
PPU_CC := $(PS3DEV)/ppu/bin/ppu-gcc
PPU_OBJDUMP := $(PS3DEV)/ppu/bin/ppu-objdump
BUILD_DIR ?= build
TARGET := $(BUILD_DIR)/Onix360-PS3.elf
SOURCE := src/main.c

.PHONY: all clean verify-toolchain
all: $(TARGET)

verify-toolchain:
	@test -x "$(PPU_CC)" || { echo "Missing PPU compiler: $(PPU_CC)" >&2; exit 1; }
	@$(PPU_CC) --version

$(TARGET): $(SOURCE)
	@mkdir -p "$(BUILD_DIR)"
	$(PPU_CC) -std=gnu11 -O2 -Wall -Wextra -Werror -mcpu=cell -mhard-float -ffunction-sections -fdata-sections -o "$@" "$<"
	$(PPU_OBJDUMP) -f "$@" | grep -q 'file format elf64-powerpc'

clean:
	rm -rf "$(BUILD_DIR)"
