# S1 bring-up firmware for the CH32X035 board.
# "make" builds only. "make flash-boot" writes bringup.bin through the USB ISP
# bootloader. Hold BOOT while you connect the board before you start it.
# Without BOOT, use tools/s1-session.sh jump-flash: it sends the "bootloader"
# command, then flashes.

all : build

TARGET := bringup
TARGET_MCU := CH32X035

CH32FUN := ../ch32fun/ch32fun
ADDITIONAL_C_FILES := ../ch32fun/extralibs/fsusb.c

# Compiler (decision D13).
XPACK := $(HOME)/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1
PREFIX := $(XPACK)/bin/riscv-none-elf
NEWLIB := $(XPACK)/riscv-none-elf/include

# Flash tool (decisions D14, D15). S0 installed only the nightly build.
WCHISP := $(HOME)/toolchains/wchisp-nightly-20261115/bin/wchisp

# Version and build time for the "v" reply. The build time is UTC.
BRINGUP_VERSION := 0.2
BUILD_DATE := $(shell date -u +%Y-%m-%dT%H:%M:%SZ)
EXTRA_CFLAGS += -DBRINGUP_VERSION='"$(BRINGUP_VERSION)"' -DBUILD_DATE='"$(BUILD_DATE)"'

# Bootloader start method for the "bootloader" command (decision D25):
# 1 = funRebootToBootloader(), 2 = WCH EVT sequence. Example: make BOOT_METHOD=2
BOOT_METHOD ?= 1
EXTRA_CFLAGS += -DBOOT_METHOD=$(BOOT_METHOD)

include $(CH32FUN)/ch32fun.mk

# flash-boot does not build. The bootloader stays on the bus for a short time
# only, so build first with "make".
flash-boot :
	@test -f $(TARGET).bin || { echo "$(TARGET).bin is missing. Run make first."; exit 1; }
	$(WCHISP) flash $(TARGET).bin

# Remove only the outputs in this folder. Do not use cv_clean: it also removes
# the shared generated linker script in ../ch32fun/ch32fun/.
clean :
	rm -f $(TARGET).elf $(TARGET).bin $(TARGET)_ext.bin $(TARGET).hex $(TARGET).lst $(TARGET).map

.PHONY : all flash-boot clean
