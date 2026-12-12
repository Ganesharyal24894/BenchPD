# pps-ctrl firmware for the WeAct CH32X035F8U6 board.
#
# make             Build, then run the source, symbol and size checks.
#                  It does not flash.
# make flash       Same checks, then write main.bin through the WCH-LinkE
#                  (minichlink -w main.bin flash -b, as FLASH_COMMAND in
#                  ch32fun.mk). The chip restarts after the write.
# make terminal    Open the SDI terminal (minichlink -T, ch32fun.mk). This
#                  restarts the chip (see README.md).
# make test        Build and run the host tests in test/ (no board).
# make clean       Remove the build outputs in this folder.
#
# Build option:
#   PPS_V_FLOOR_MV=<mV>  lowest PPS set point voltage (default 0: the APDO
#                        minimum). Example: make PPS_V_FLOOR_MV=4000

all : check

# ch32fun.mk compiles $(TARGET).c, so the outputs are main.elf, main.bin.
TARGET := main
TARGET_MCU := CH32X035

CH32FUN := ../ch32fun/ch32fun
# Do not add extralibs/usbd.c: it turns off the SDI debug pins (usbd.c
# line 68). The SDI link is the only control channel.
ADDITIONAL_C_FILES := crc32.c pd_msg.c pd_phy.c pd_policy.c cmd.c out.c console.c sdi.c

# Compiler (pd-detect decision D13).
XPACK := $(HOME)/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1
PREFIX := $(XPACK)/bin/riscv-none-elf
NEWLIB := $(XPACK)/riscv-none-elf/include

# Image limit (task brief): 32 KB.
CODE_LIMIT := 32768

FW_VERSION := 0.1.0
BUILD_DATE := $(shell date -u +%Y-%m-%dT%H:%M:%SZ)
PPS_V_FLOOR_MV ?= 0
EXTRA_CFLAGS += -DFW_VERSION='"$(FW_VERSION)"' -DBUILD_DATE='"$(BUILD_DATE)"' \
	-DPPS_V_FLOOR_MV=$(PPS_V_FLOOR_MV)u
# Includes use the layer prefix, for example "pd/pd_msg.h".
EXTRA_CFLAGS += -Isrc

include $(CH32FUN)/ch32fun.mk

# Build again when a local header or this Makefile changes.
HDRS := $(wildcard *.h src/*/*.h)
$(TARGET).elf : $(HDRS) Makefile

# The project files get -Wextra -Werror. ch32fun.c does not (it is pinned
# and gives -Wextra warnings), so this is a separate compile without output.
LOCAL_C := main.c $(ADDITIONAL_C_FILES)
strict : $(LOCAL_C) $(HDRS)
	$(PREFIX)-gcc -fsyntax-only $(CFLAGS) -Wextra -Werror $(LOCAL_C)

check : strict $(TARGET).bin
	NM=$(PREFIX)-nm ./check_pps.sh . $(TARGET).elf
	@size=$$(stat -c %s $(TARGET).bin); \
	if [ $$size -gt $(CODE_LIMIT) ]; then \
		echo "size check: FAIL: $(TARGET).bin is $$size bytes, limit $(CODE_LIMIT) bytes"; \
		exit 1; \
	fi; \
	echo "size check: passed: $(TARGET).bin is $$size bytes, limit $(CODE_LIMIT) bytes"

# FLASH_COMMAND in ch32fun.mk line 435: minichlink -w $< flash -b.
flash : check $(MINICHLINK)/minichlink
	$(MINICHLINK)/minichlink -w $(TARGET).bin flash -b

# Host tests (no board, no device access).
HOST_CC ?= cc
HOST_SRC := test/test_host.c test/stub_phy.c pd_msg.c crc32.c cmd.c out.c console.c pd_policy.c
test :
	$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -O1 -DHOST_TEST -DFW_VERSION='"host"' -I. \
		-o test/test_host $(HOST_SRC)
	./test/test_host

# Remove only the outputs in this folder. Do not use cv_clean: it also
# removes the shared generated linker script in ../ch32fun/ch32fun/.
clean :
	rm -f $(TARGET).elf $(TARGET).bin $(TARGET)_ext.bin $(TARGET).hex $(TARGET).lst $(TARGET).map
	rm -f test/test_host test/test_host_*

.PHONY : all check strict flash test clean
