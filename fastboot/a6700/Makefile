# Bare-metal fastboot payload for Sony ILCE-6700 (A6700, FW 2.00) AP.
# Based on DavidBuchanan314/ILCE-7M4-RE payloads/fastboot; staged at 0xFE020000
# via the BootROM serial-boot protocol.

CROSS   ?= aarch64-linux-gnu-
CC      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
OBJDUMP := $(CROSS)objdump

TARGET := fastboot_a6700
BUILD  := build

# -mgeneral-regs-only: FP/SIMD would need CPACR/CPTR set up before first use.
# -mstrict-align: the MMU is off, so every access is Device memory, where
# unaligned accesses fault.
CFLAGS := -march=armv8-a -mgeneral-regs-only -mbranch-protection=none \
          -mstrict-align \
          -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-common \
          -ffunction-sections -fdata-sections \
          -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Iinclude

LDFLAGS := -T fastboot.ld -nostdlib -Wl,--gc-sections -Wl,-Map=$(BUILD)/$(TARGET).map \
           -Wl,--build-id=none

SRCS_C := $(wildcard src/*.c)
SRCS_S := $(wildcard src/*.S)
OBJS   := $(patsubst src/%.S,$(BUILD)/%.o,$(SRCS_S)) \
          $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS_C))

.PHONY: all clean disasm

all: $(BUILD)/$(TARGET).bin

$(BUILD)/$(TARGET).bin: $(BUILD)/$(TARGET).elf
	$(OBJCOPY) -O binary $< $@
	@echo "=== $@: $$(stat -c%s $@) bytes ==="

$(BUILD)/$(TARGET).elf: $(OBJS) fastboot.ld
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS)

$(BUILD)/%.o: src/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/%.o: src/%.S | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

disasm: $(BUILD)/$(TARGET).elf
	$(OBJDUMP) -d $<

clean:
	rm -rf $(BUILD)
