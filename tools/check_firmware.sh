#!/usr/bin/env bash
# Static checks for the pd-detect firmware (plan rule 4, section S3).
#
# Usage: check_firmware.sh SOURCE_DIR [ELF_FILE]
#
# 1. Source check (the proof). It reads all source files in SOURCE_DIR
#    (*.c, *.h, *.S, *.s, *.ld, Makefile). Build outputs (.lst, .map, .elf)
#    are not read. It fails:
#    - on each line that names PD_TX_EN, unless every use on the line has the
#      form "~PD_TX_EN". That form can only clear the bit, for example
#      "USBPD->CONTROL &= ~PD_TX_EN;".
#    - on each use of BMC_TX_SZ, TX_SEL, IE_TX_END, PD_RST_EN, CC_PU_, CC_LVE,
#      CC_PD, SendMessage or SelectPDO.
#    Comments count too. Do not name these words in a comment.
#    The check cannot see a raw number that sets a transmit bit. Always use
#    the register bit names.
# 2. Symbol check (only if ELF_FILE is given). It fails if the ELF has the
#    symbol WaitForDebuggerToAttach, SetupDebugPrintf or handle_debug_input.
#    With -flto the compiler can inline static functions, so this check is
#    not the proof.
#
# Environment: NM is the nm program (default: the xPack riscv-none-elf-nm).
# Exit code: 0 if all checks pass, 1 if a check fails, 2 on a usage error.

set -u

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
	echo "usage: $0 SOURCE_DIR [ELF_FILE]" >&2
	exit 2
fi

src_dir=$1
elf=${2:-}
NM=${NM:-$HOME/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1/bin/riscv-none-elf-nm}
fail=0

if [ ! -d "$src_dir" ]; then
	echo "check_firmware: no folder $src_dir" >&2
	exit 2
fi

mapfile -t files < <(find "$src_dir" -maxdepth 1 -type f \
	\( -name '*.c' -o -name '*.h' -o -name '*.S' -o -name '*.s' -o -name '*.ld' \
	   -o -name 'Makefile' -o -name '*.mk' \) | sort)

if [ ${#files[@]} -eq 0 ]; then
	echo "check_firmware: FAIL: no source files in $src_dir" >&2
	exit 1
fi

# 1a. PD_TX_EN: remove each "~PD_TX_EN" (spaces allowed after "~"). If the
# word PD_TX_EN is still on the line, the line can set the bit.
hits=$(grep -nH -w 'PD_TX_EN' "${files[@]}" \
	| sed -E 's/~[[:space:]]*PD_TX_EN\b/~CLEARED/g' \
	| grep -w 'PD_TX_EN')
if [ -n "$hits" ]; then
	echo "check_firmware: FAIL: PD_TX_EN is used in a form that can set it:" >&2
	echo "$hits" >&2
	fail=1
fi

# 1b. Words for the transmit path, Hard Reset by the chip, and CC pull-up,
# low-voltage drive and pull-down control. CC_PU_ and TX_SEL also match the
# longer names that start with them (CC_PU_330, TX_SEL2_MASK and so on).
hits=$(grep -nH -E 'BMC_TX_SZ|TX_SEL|IE_TX_END|PD_RST_EN|CC_PU_|CC_LVE|\bCC_PD\b|SendMessage|SelectPDO' \
	"${files[@]}")
if [ -n "$hits" ]; then
	echo "check_firmware: FAIL: a forbidden word is used:" >&2
	echo "$hits" >&2
	fail=1
fi

if [ $fail -eq 0 ]; then
	echo "check_firmware: source check passed (${#files[@]} files in $src_dir)"
fi

# 2. Symbol check.
if [ -n "$elf" ]; then
	if [ ! -f "$elf" ]; then
		echo "check_firmware: FAIL: no ELF file $elf" >&2
		exit 1
	fi
	if ! syms=$("$NM" "$elf"); then
		echo "check_firmware: FAIL: $NM could not read $elf" >&2
		exit 1
	fi
	bad=$(printf '%s\n' "$syms" | awk '{ print $NF }' \
		| grep -x -E 'WaitForDebuggerToAttach|SetupDebugPrintf|handle_debug_input')
	if [ -n "$bad" ]; then
		echo "check_firmware: FAIL: debug print symbols in $elf:" >&2
		echo "$bad" >&2
		fail=1
	else
		echo "check_firmware: symbol check passed ($elf)"
	fi
fi

exit $fail
