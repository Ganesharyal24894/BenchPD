# pd-detect firmware for the CH32X035 board (plan section S3).
#
# make             Source check, build, symbol check and size check. It does
#                  not flash (plan rule 5).
# make flash       Run the same checks, send the "bootloader" command with
#                  tools/pdlog, then write main.bin with wchisp (S6, D25).
# make flash-boot  Run the same checks, then write main.bin through the USB
#                  ISP bootloader. Hold BOOT while you connect the board first.
# make test        Build and run the host tests in test/ (no board).
# make clean       Remove the build outputs in this folder.
#
# Build options (give them to each make command, for example
# "make flash LOG_TEST=1"):
#   BOOT_METHOD=1|2  bootloader start method (D25), default 1
#   LOG_TEST=1       log of 4 pages only (plan S4, verify 4)
#   CRC_CHECK=0      no PD CRC check, flag CRC_NOT_CHECKED (D11)
#   LOOP_TEST=1      test only: reset after the boot entry of records 1-8,
#                    for the loop cap test (plan S4, verify 3). Erase first.
#
# Before each reflash, save the records with tools/pdlog (plan rule 6).

all : check

# ch32fun.mk compiles $(TARGET).c, so the outputs are main.elf, main.bin and
# so on.
TARGET := main
TARGET_MCU := CH32X035

CH32FUN := ../ch32fun/ch32fun
ADDITIONAL_C_FILES := ../ch32fun/extralibs/fsusb.c usb_cdc.c crc32.c flash_fast.c log_store.c \
	pd_capture.c pd_listen.c report.c

# Compiler (decision D13).
XPACK := $(HOME)/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1
PREFIX := $(XPACK)/bin/riscv-none-elf
NEWLIB := $(XPACK)/riscv-none-elf/include

# Flash tool (decisions D14, D15). S0 installed only the nightly build.
WCHISP := $(HOME)/toolchains/wchisp-nightly-20261115/bin/wchisp

# Static checks (plan rule 4).
CHECK_FIRMWARE := ../../tools/check_firmware.sh

# Host tool (plan S2, S6).
PDLOG := ../../tools/pdlog

# Code limit (decision D22). The log area starts at 0x08008000. The linker
# script puts the image at address 0, which the chip maps to 0x08000000. So
# the image must be at most 0x8000 bytes.
CODE_LIMIT := 32768

# Version and build time for the "info" reply. The build time is UTC.
FW_VERSION := 0.2.0
BUILD_DATE := $(shell date -u +%Y-%m-%dT%H:%M:%SZ)
EXTRA_CFLAGS += -DFW_VERSION='"$(FW_VERSION)"' -DBUILD_DATE='"$(BUILD_DATE)"'

BOOT_METHOD ?= 1
LOG_TEST ?= 0
CRC_CHECK ?= 1
LOOP_TEST ?= 0
EXTRA_CFLAGS += -DBOOT_METHOD=$(BOOT_METHOD) -DLOG_TEST=$(LOG_TEST) -DCRC_CHECK=$(CRC_CHECK) \
	-DLOOP_TEST=$(LOOP_TEST)

include $(CH32FUN)/ch32fun.mk

# Build again when a local header or this Makefile changes. ch32fun.mk lists
# only the .c files.
$(TARGET).elf : $(wildcard *.h) Makefile

# Run the source check before the link. If it fails, no new image is made.
$(TARGET).elf : | srccheck

srccheck :
	$(CHECK_FIRMWARE) .

# Source check again, the symbol check and the size check.
check : $(TARGET).bin
	NM=$(PREFIX)-nm $(CHECK_FIRMWARE) . $(TARGET).elf
	@size=$$(stat -c %s $(TARGET).bin); \
	if [ $$size -gt $(CODE_LIMIT) ]; then \
		echo "size check: FAIL: $(TARGET).bin is $$size bytes. The limit is $(CODE_LIMIT) bytes (log area at 0x08008000)."; \
		exit 1; \
	fi; \
	echo "size check: passed: $(TARGET).bin is $$size bytes, limit $(CODE_LIMIT) bytes"

# flash-boot does the same checks first. ch32fun.mk makes the generated linker
# script a phony target, so each run links main.elf again (about 0.5 s) and
# the build date in "info" changes. The bootloader stays on the bus for a
# short time only, so run "make" first to find build errors.
flash-boot : check
	$(WCHISP) flash $(TARGET).bin

# Reflash without the BOOT button (S6). If the board does not start the
# bootloader, use the BOOT button path.
flash : check
	@if $(PDLOG) bootloader --yes; then \
		$(WCHISP) flash $(TARGET).bin; \
	else \
		echo "Hold BOOT and reconnect the board, then run make flash-boot"; \
		exit 1; \
	fi

# Host tests (no board, no device access). They use the host C compiler.
HOST_CC ?= cc
test :
	$(HOST_CC) -std=gnu11 -Wall -Wextra -O1 -DHOST_TEST -DLOG_TEST=1 -I. -o test/test_host_logtest \
		test/test_host.c test/host_stubs.c crc32.c log_store.c pd_capture.c report.c
	$(HOST_CC) -std=gnu11 -Wall -Wextra -O1 -DHOST_TEST -DLOG_TEST=0 -I. -o test/test_host \
		test/test_host.c test/host_stubs.c crc32.c log_store.c pd_capture.c report.c
	./test/test_host
	./test/test_host_logtest

# Remove only the outputs in this folder. Do not use cv_clean: it also removes
# the shared generated linker script in ../ch32fun/ch32fun/.
clean :
	rm -f $(TARGET).elf $(TARGET).bin $(TARGET)_ext.bin $(TARGET).hex $(TARGET).lst $(TARGET).map
	rm -f test/test_host test/test_host_logtest

.PHONY : all check srccheck flash flash-boot test clean
