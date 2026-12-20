# pps-ctrl firmware for the WeAct CH32X035F8U6 board.
#
# make             Build, then run the source, symbol and size checks.
#                  It does not flash.
# make flash       Same checks, then write main.bin through the WCH-LinkE
#                  (minichlink -w main.bin flash -b, as FLASH_COMMAND in
#                  ch32fun.mk). The chip restarts after the write.
# make flash-usb   Same checks, then write main.bin through the USB ISP
#                  bootloader (wchisp). Charger off, hold BOOT (K1), connect
#                  the laptop cable, run this within about 9 s (the
#                  bootloader leaves USB after 9.66 s).
#
# Service mode: the firmware reads the encoder switch (PA5) at each reset.
# Knob pressed: SDI stays on for that boot (WCH-LinkE, SDI terminal). Else
# SDI goes off and the debug header is the UART. These restart the chip, so
# press the knob for them when SDI must stay on: make flash (-b), make
# terminal (-T), and a Hard Reset that takes VBUS away. make attach (-kT)
# does not restart it.
# make probe       Build probe.bin, the encoder measurement image: the same
#                  firmware with SDI always on, and a line with the raw
#                  count, the clicks and the switch level after each
#                  movement (README.md, "Measure the encoder").
# make flash-probe Write probe.bin through the WCH-LinkE. Write main.bin
#                  again after the measurement.
# make terminal    Open the SDI terminal (minichlink -T, ch32fun.mk). This
#                  restarts the chip (see README.md).
# make attach      Open the SDI terminal with no chip restart (minichlink
#                  -kT). It builds nothing except minichlink, if missing.
# make test        Build and run the host tests in test/ (no board), one
#                  binary per layer (test/test_host_*). The binaries with
#                  floor branches run again with PPS_V_FLOOR_MV=4000.
# make clean       Remove the build outputs in this folder.
#
# Sources: main.c and funconfig.h in this folder; the layers in src/lib,
# src/pd, src/app and src/board (see README.md, Folders). The source lists
# below are explicit.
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
ADDITIONAL_C_FILES := src/lib/crc32.c src/pd/pd_msg.c src/board/pd_phy.c src/pd/pd_policy.c \
	src/app/cmd.c src/lib/out.c src/app/console.c src/board/sdi.c src/pd/pps_limits.c \
	src/app/ctl.c src/app/report.c src/board/board.c \
	src/lib/gfx.c src/lib/font5x7.c src/app/keys.c src/app/view.c src/app/panel.c \
	src/board/i2c_bb.c src/board/ina228.c src/board/display.c src/board/encoder.c src/board/flash.c \
	src/app/settings.c src/board/uart.c

# Compiler (pd-detect decision D13).
XPACK := $(HOME)/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1
PREFIX := $(XPACK)/bin/riscv-none-elf
NEWLIB := $(XPACK)/riscv-none-elf/include

# Image limit: 40 KB (control panel D61, owner 2026-12-14; was 32 KB). The
# settings pages from 0x0800F600 stay above it (check below).
CODE_LIMIT := 40960

FW_VERSION := 0.1.1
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

# The settings record is in the last 2 flash pages from 0x0800F600
# (control panel D40): the image must end below them.
SETTINGS_PAGE_OFFSET := 62976
check : strict $(TARGET).bin
	NM=$(PREFIX)-nm ./check_pps.sh . $(TARGET).elf
	@if [ $(CODE_LIMIT) -gt $(SETTINGS_PAGE_OFFSET) ]; then \
		echo "size check: FAIL: CODE_LIMIT $(CODE_LIMIT) reaches the settings pages at offset $(SETTINGS_PAGE_OFFSET)"; \
		exit 1; \
	fi
	@size=$$(stat -c %s $(TARGET).bin); \
	if [ $$size -gt $(CODE_LIMIT) ]; then \
		echo "size check: FAIL: $(TARGET).bin is $$size bytes, limit $(CODE_LIMIT) bytes"; \
		exit 1; \
	fi; \
	echo "size check: passed: $(TARGET).bin is $$size bytes, limit $(CODE_LIMIT) bytes"

# FLASH_COMMAND in ch32fun.mk line 435: minichlink -w $< flash -b.
flash : check $(MINICHLINK)/minichlink
	$(MINICHLINK)/minichlink -w $(TARGET).bin flash -b

# USB ISP flash (control panel D21, as pd-detect flash-boot). The
# bootloader stays on USB for a short time only, so run make first to find
# build errors.
WCHISP := $(HOME)/toolchains/wchisp-nightly-20261115/bin/wchisp
flash-usb : check
	$(WCHISP) flash $(TARGET).bin

# Encoder measurement image. It has its own output files, so main.bin never
# holds the probe code. It is built again on each run.
probe : strict-probe probe.bin
	NM=$(PREFIX)-nm ./check_pps.sh . probe.elf
probe.elf : $(FILES_TO_COMPILE) $(LINKER_SCRIPT) FORCE
	$(PREFIX)-gcc -o $@ $(FILES_TO_COMPILE) $(CFLAGS) -DENCODER_PROBE $(LDFLAGS) -Wl,-Map=probe.map
probe.bin : probe.elf
	$(PREFIX)-objcopy -R .storage -O binary $< $@
strict-probe : $(LOCAL_C) $(HDRS)
	$(PREFIX)-gcc -fsyntax-only $(CFLAGS) -DENCODER_PROBE -Wextra -Werror $(LOCAL_C)
flash-probe : probe $(MINICHLINK)/minichlink
	$(MINICHLINK)/minichlink -w probe.bin flash -b
FORCE :

# SDI terminal with no chip restart. -k skips the programmer
# initialization (minichlink.c); no check, no firmware build.
attach : $(MINICHLINK)/minichlink
	$(MINICHLINK)/minichlink -kT

# Host tests (no board, no device access). One binary per layer; each
# links only the sources of its layers, so a hidden dependency gives a
# link error.
SRC_LIB := src/lib/crc32.c src/lib/out.c src/lib/gfx.c src/lib/font5x7.c
SRC_PD  := src/pd/pd_msg.c src/pd/pps_limits.c src/pd/pd_policy.c
SRC_APP := src/app/cmd.c src/app/ctl.c src/app/report.c src/app/console.c src/app/keys.c \
	src/app/view.c src/app/panel.c src/app/settings.c
SRC_BOARD := src/board/board.c src/board/pd_phy.c src/board/sdi.c src/board/i2c_bb.c \
	src/board/display.c src/board/encoder.c src/board/flash.c src/board/uart.c

HOST_CC ?= cc
HOST_CFLAGS := -std=gnu11 -Wall -Wextra -Werror -O1 -DHOST_TEST \
	-DFW_VERSION='"host"' -Isrc -Itest
HOST_TESTS := lib pd_msg pps_limits cmd sink keys keys_knob4 panel settings display \
	pps_limits_floor4000 sink_floor4000 panel_floor4000 settings_floor4000

TEST_SRC_lib        := test/test_lib.c test/test.c $(SRC_LIB)
TEST_SRC_pd_msg     := test/test_pd_msg.c test/test.c src/pd/pd_msg.c
TEST_SRC_pps_limits := test/test_pps_limits.c test/test.c src/pd/pd_msg.c src/pd/pps_limits.c
TEST_SRC_cmd        := test/test_cmd.c test/test.c src/app/cmd.c
TEST_SRC_sink       := test/test_sink.c test/test.c test/sink_fixture.c test/fakes/stub_phy.c \
	$(SRC_LIB) $(SRC_PD) $(SRC_APP)
TEST_SRC_keys       := test/test_keys.c test/test.c src/app/keys.c
TEST_SRC_keys_knob4 := $(TEST_SRC_keys)
TEST_SRC_panel      := test/test_panel.c test/test.c test/sink_fixture.c test/fakes/stub_phy.c \
	test/fakes/fake_flash.c $(SRC_LIB) $(SRC_PD) $(SRC_APP)
TEST_SRC_display    := test/test_display.c test/test.c src/board/display.c src/lib/gfx.c src/lib/font5x7.c
TEST_SRC_settings   := test/test_settings.c test/test.c test/sink_fixture.c test/fakes/stub_phy.c \
	test/fakes/fake_flash.c $(SRC_LIB) $(SRC_PD) $(SRC_APP)
# Extra compiler options per binary. The panel test adds a menu item and
# reads the golden frames (control panel D29) from test/golden.
TEST_CFLAGS_panel   := -DPANEL_TEST_ITEM -DGOLDEN_DIR='"test/golden"'

# The key tests run again with other values for the counts per click and the
# direction, for another encoder type (control panel D65).
TEST_CFLAGS_keys_knob4 := -DKEYS_KNOB_COUNTS=4 -DKEYS_KNOB_DIR=-1

# The binaries with floor branches in their tests run again with the
# voltage floor 4000 mV (make PPS_V_FLOOR_MV=4000).
FLOOR_4000 := -DPPS_V_FLOOR_MV=4000u
TEST_SRC_pps_limits_floor4000 := $(TEST_SRC_pps_limits)
TEST_SRC_sink_floor4000       := $(TEST_SRC_sink)
TEST_SRC_panel_floor4000      := $(TEST_SRC_panel)
TEST_SRC_settings_floor4000   := $(TEST_SRC_settings)
TEST_CFLAGS_pps_limits_floor4000 := $(FLOOR_4000)
TEST_CFLAGS_sink_floor4000       := $(FLOOR_4000)
TEST_CFLAGS_panel_floor4000      := $(TEST_CFLAGS_panel) $(FLOOR_4000)
TEST_CFLAGS_settings_floor4000   := $(FLOOR_4000)

# "test" builds all binaries on each run, so a changed header is never
# missed. A compile error stops at once. A failed test binary does not stop
# the other binaries; the target fails at the end. keys.c must refuse 1
# count per click (no room for the hysteresis).
test :
	@fail=0; \
	$(foreach t,$(HOST_TESTS), \
		$(HOST_CC) $(HOST_CFLAGS) $(TEST_CFLAGS_$(t)) -o test/test_host_$(t) $(TEST_SRC_$(t)) || exit 1; \
		echo "test_host_$(t):"; \
		./test/test_host_$(t) || fail=1; ) \
	if $(HOST_CC) $(HOST_CFLAGS) -DKEYS_KNOB_COUNTS=1 -fsyntax-only src/app/keys.c 2>/dev/null; then \
		echo "FAIL: src/app/keys.c accepts 1 count per click"; fail=1; \
	fi; \
	exit $$fail

# Remove only the outputs in this folder. Do not use cv_clean: it also
# removes the shared generated linker script in ../ch32fun/ch32fun/.
clean :
	rm -f $(TARGET).elf $(TARGET).bin $(TARGET)_ext.bin $(TARGET).hex $(TARGET).lst $(TARGET).map
	rm -f probe.elf probe.bin probe.map
	rm -f test/test_host test/test_host_*

.PHONY : all check strict flash flash-usb attach probe strict-probe flash-probe test clean FORCE
