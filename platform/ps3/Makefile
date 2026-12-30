# Initial PS3 PPU cross-build for the Onix360 homebrew bootstrap.
# This builds and validates a diagnostic ELF only; it is not a packaged SELF.
PS3DEV ?= /usr/local/ps3dev
PPU_CC ?= $(PS3DEV)/ppu/bin/ppu-gcc
PPU_OBJDUMP ?= ppu-objdump
BUILD_DIR ?= build
TARGET := $(BUILD_DIR)/Onix360-PS3.elf
SOURCE := platform/ps3/src/main.c

.PHONY: all clean verify-toolchain verify-elf
all: $(TARGET)

verify-toolchain:
	@test -x "$(PPU_CC)" || { echo "Missing PPU compiler: $(PPU_CC)" >&2; exit 1; }
	@command -v "$(PPU_OBJDUMP)" >/dev/null 2>&1 || { echo "Missing PPU objdump in PATH: $(PPU_OBJDUMP)" >&2; exit 1; }
	@$(PPU_CC) --version
	@$(PPU_OBJDUMP) --version

$(TARGET): $(SOURCE) | verify-toolchain
	@mkdir -p "$(BUILD_DIR)"
	$(PPU_CC) -std=gnu11 -O2 -Wall -Wextra -Werror -mcpu=cell -mhard-float -ffunction-sections -fdata-sections -o "$@" "$<"
	@set -- $$(od -An -tx1 -N20 "$@"); \
	  test "$$1" = "7f" -a "$$2" = "45" -a "$$3" = "4c" -a "$$4" = "46" -a \
	       "$$5" = "02" -a "$$6" = "02" -a "${19}" = "00" -a "${20}" = "15" || { \
	    echo "Invalid PS3 PPU ELF: expected ELF64 big-endian EM_PPC64" >&2; exit 1; }
	@$(PPU_OBJDUMP) -f "$@" | grep -q 'file format elf64-powerpc' || { \
	  echo "Invalid PS3 PPU ELF: objdump did not identify elf64-powerpc" >&2; exit 1; }

verify-elf: $(TARGET)
	@echo "Verified PS3 PPU ELF: $(TARGET)"

clean:
	rm -rf "$(BUILD_DIR)"
