#!/usr/bin/env bash
# Static checks for the pps-ctrl firmware.
#
# Usage: check_pps.sh SOURCE_DIR ELF_FILE
#
# 1. Source check (*.c, *.h, Makefile in SOURCE_DIR and all its subfolders,
#    not test/). It fails on:
#    - AFIO->PCFR1 outside src/board/board.c (SWJ_CFG can turn off the SDI
#      pins; control panel D11: one place, board_debug_pins_to_uart())
#    - a sleep instruction (__WFI, __WFE, "wfi")
#    - extralibs/usbd.c in the build (it turns off the SDI pins)
#    - a PD_RST_EN or CC_PU_ value that sets the bit (comments are allowed)
#    - a write to a FLASH-> register outside src/board/flash.c, any option
#      byte access (OBKEYR, OB->) and any write to FLASH->STATR (it also
#      changes BOOT_MODE and BOOT_LOCK) (control panel D43)
# 2. Layer check (src/, plan section 3). It fails on an include of:
#    - app/ or board/ in src/lib/ or src/pd/, and pd/ in src/lib/
#    - board/ in src/app/
#    - app/ in src/board/
#    - ch32fun.h outside src/board/, main.c and src/lib/out.c
#    - a path that starts with src/ or ../ (in all checked files): it
#      gets past the layer prefix rules
#    - font_8x8.h (in all checked files): licence guard, the ch32fun 8x8
#      font data is GPL-2.0 (control panel D26)
# 3. Symbol check: the ELF must not have the blocking ch32fun print
#    functions or the debugger wait.
#
# Environment: NM is the nm program.
# Exit code: 0 if all checks pass, 1 if a check fails, 2 on a usage error.

set -u

if [ $# -ne 2 ]; then
	echo "usage: $0 SOURCE_DIR ELF_FILE" >&2
	exit 2
fi
src_dir=$1
elf=$2
NM=${NM:-$HOME/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1/bin/riscv-none-elf-nm}
fail=0

mapfile -t files < <(find "$src_dir" -path "$src_dir/test" -prune -o -type f \
	\( -name '*.c' -o -name '*.h' -o -name 'Makefile' \) -print | sort)

hits=$(grep -nHE '__WFI|__WFE|"wfi|\bwfi\b *"|CC_PU_(330|180|80)|\| *PD_RST_EN|PD_RST_EN *\|' "${files[@]}")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: forbidden register use:" >&2
	echo "$hits" >&2
	fail=1
fi

# SDI lock-out risk in one place: AFIO->PCFR1 only in src/board/board.c.
hits=$(grep -nHE 'AFIO->PCFR1' "${files[@]}" | grep -vE "^$src_dir/src/board/board\.c:")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: AFIO->PCFR1 only in src/board/board.c (it can turn off the SDI pins):" >&2
	echo "$hits" >&2
	fail=1
fi

# Flash: register writes only in the flash driver; no option bytes; never
# a write to FLASH->STATR.
wr='[[:space:]]*(=[^=]|\|=|&=|\^=)'
hits=$(grep -nHE "FLASH->[A-Z_]+${wr}" "${files[@]}" | grep -vE "^$src_dir/src/board/flash\.c:")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: FLASH-> register writes only in src/board/flash.c:" >&2
	echo "$hits" >&2
	fail=1
fi
hits=$(grep -nHE 'OBKEYR|OB->' "${files[@]}")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: no option byte access (OBKEYR, OB->):" >&2
	echo "$hits" >&2
	fail=1
fi
hits=$(grep -nHE "FLASH->STATR${wr}" "${files[@]}")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: no write to FLASH->STATR (it changes BOOT_MODE and BOOT_LOCK):" >&2
	echo "$hits" >&2
	fail=1
fi

hits=$(grep -nH -E '^[^#]*usbd\.c' "$src_dir/Makefile")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: usbd.c is in the build:" >&2
	echo "$hits" >&2
	fail=1
fi

# Layer check: forbidden include folders per layer.
inc='^[[:space:]]*#[[:space:]]*include[[:space:]]*["<]'
layer_check()
{
	local dir=$src_dir/src/$1
	[ -d "$dir" ] || return 0
	local h
	h=$(grep -rnHE --include='*.c' --include='*.h' "$inc($2)/" "$dir")
	if [ -n "$h" ]; then
		echo "check_pps: FAIL: layer rule: src/$1 must not include $2:" >&2
		echo "$h" >&2
		fail=1
	fi
}
layer_check lib 'pd|app|board'
layer_check pd 'app|board'
layer_check app 'board'
layer_check board 'app'

hits=$(grep -nHE "${inc}(src/|\.\./)" "${files[@]}")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: layer rule: include paths start with the layer (pd/...), not src/ or ../:" >&2
	echo "$hits" >&2
	fail=1
fi

hits=$(grep -nHE "${inc}([^\">]*/)?font_8x8\.h[\">]" "${files[@]}")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: licence rule: font_8x8.h is GPL-2.0; use lib/font5x7.h:" >&2
	echo "$hits" >&2
	fail=1
fi

hits=$(grep -nHE "${inc}ch32fun\.h[\">]" "${files[@]}" |
	grep -vE "^($src_dir/src/board/[^:]*|$src_dir/main\.c|$src_dir/src/lib/out\.c):")
if [ -n "$hits" ]; then
	echo "check_pps: FAIL: layer rule: ch32fun.h only in src/board/, main.c, src/lib/out.c:" >&2
	echo "$hits" >&2
	fail=1
fi

if [ ! -f "$elf" ]; then
	echo "check_pps: FAIL: no ELF file $elf" >&2
	exit 1
fi
syms=$("$NM" "$elf" | awk '{print $NF}')
for s in printf puts putchar _write vprintf PrintHex poll_input handle_debug_input \
	WaitForDebuggerToAttach SetupDebugPrintf; do
	if echo "$syms" | grep -qx "$s"; then
		echo "check_pps: FAIL: the ELF has the symbol $s" >&2
		fail=1
	fi
done

if [ $fail -eq 0 ]; then
	echo "check_pps: passed (source and symbols)"
fi
exit $fail
