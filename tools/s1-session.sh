#!/usr/bin/env bash
# S1 owner session helper (plan section S1).
#
# Usage: tools/s1-session.sh MODE [TIMEOUT_S]
#
# MODE:
#   passive    Wait for the bootloader. Send no command. Watch the bus for
#              S1_WATCH_S seconds (default 60). (S1 step 1.2-1.3)
#   info       Wait for the bootloader. Run "wchisp info" at once, then once
#              per second for 30 s. (S1 step 1.4)
#   unprotect  Wait for the bootloader. Run "wchisp config reset" at once,
#              then "wchisp info". (S1 step 2)
#   flash      Build first. Wait for the bootloader. Run "wchisp info", then
#              "make -C firmware/bringup flash-boot" at once. (S1 step 3)
#   wait-app   Wait for the firmware (1209:d035 "PD-Detect bringup"). Run
#              "tools/pdlog --cmd v" and the ModemManager checks. (S1 step 4)
#   jump-flash Build first. Wait for the firmware. Run "tools/pdlog bootloader
#              --yes", then "make -C firmware/bringup flash-boot" at once.
#              Then wait for the firmware and run "tools/pdlog --cmd v".
#              No owner action. (Replaces S1 step 5, plan S6, decision D25)
#
# TIMEOUT_S: time to wait for the device, in whole seconds. Default 300.
#
# Environment:
#   S1_NOTES_DIR        folder for the logs (default notes/pd-detect)
#   S1_WATCH_S          watch time after the action (default 60 for passive,
#                       10 for flash)
#   S1_MM_DELAY_S       time from add to the ModemManager checks (default 15)
#   S1_SKIP_RULE_CHECK  1: do not stop when the udev rule is not installed
#   S1_BOOT_METHOD      1 or 2: BOOT_METHOD for the build in modes flash and
#                       jump-flash (default 1, decision D25)
#   WCHISP              path of the wchisp binary
#   PDLOG, S1_SYSFS     other pdlog path and sysfs folder, for script tests only
#
# Safety rules (plan rules 1 and 2, decision D6):
# - The script finds devices only in /sys/bus/usb/devices. It never opens a
#   /dev/ttyUSB* port and never looks in /dev.
# - It never gives wchisp the options --serial, -s or --port.
# - It runs wchisp only after the bootloader ID is on the bus.
#
# Exit codes: 0 done, 2 usage or pre-check error, 3 timeout.

set -u
export LC_ALL=C

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$SCRIPT_DIR/.." && pwd)

NOTES_DIR=${S1_NOTES_DIR:-$ROOT/notes/pd-detect}
WCHISP=${WCHISP:-$HOME/toolchains/wchisp-nightly-20261115/bin/wchisp}
PDLOG=${PDLOG:-$ROOT/tools/pdlog}
BRINGUP_DIR=$ROOT/firmware/bringup
UDEV_RULE=/etc/udev/rules.d/70-ps-powersupply.rules
MM_DELAY_S=${S1_MM_DELAY_S:-15}

BOOT_IDS=("1a86:55e0" "4348:55e0")
APP_ID="1209:d035"
APP_PRODUCT="PD-Detect bringup"

SYSFS_USB=${S1_SYSFS:-/sys/bus/usb/devices}

usage() {
	echo "usage: $0 passive|info|unprotect|flash|wait-app|jump-flash [TIMEOUT_S]" >&2
	exit 2
}

MODE=${1:-}
TIMEOUT_S=${2:-300}
case "$MODE" in
	passive|info|unprotect|flash|wait-app|jump-flash) ;;
	*) usage ;;
esac
[[ "$TIMEOUT_S" =~ ^[0-9]+$ ]] && (( TIMEOUT_S >= 1 )) || usage

case "$MODE" in
	passive) WATCH_S=${S1_WATCH_S:-60} ;;
	flash|jump-flash) WATCH_S=${S1_WATCH_S:-15} ;;
	*)       WATCH_S=0 ;;
esac

# ---------------------------------------------------------------- time

now_us() { local t=$EPOCHREALTIME; echo "${t/./}"; }

# Wall clock time with milliseconds.
stamp() {
	local t=$EPOCHREALTIME
	local f=${t#*.}
	printf '%(%H:%M:%S)T.%s' "${t%.*}" "${f:0:3}"
}

# Seconds with 3 decimals from a time difference in microseconds.
fmt_s() {
	local d=$1
	printf '%d.%03d' $(( d / 1000000 )) $(( (d % 1000000) / 1000 ))
}

# Time since the reference (add time), as "t+S.mmm".
rel() {
	if [[ -n "${REF_US:-}" ]]; then
		echo "t+$(fmt_s $(( $(now_us) - REF_US )))"
	else
		echo "t+?"
	fi
}

# ---------------------------------------------------------------- logs

SID=$(date +%Y%m%d-%H%M%S)
mkdir -p "$NOTES_DIR" || exit 2
BRINGUP_LOG=$NOTES_DIR/bringup-log.md
UDEV_LOG=$NOTES_DIR/s1-udev-$SID-$MODE.log
TMPD=$(mktemp -d) || exit 2

if [[ ! -f "$BRINGUP_LOG" ]]; then
	printf '# Bring-up log (S0-S6)\n\nOne entry per owner session (plan rule 7).\n' > "$BRINGUP_LOG"
fi

log() {
	local line
	line="$(stamp) $*"
	echo "$line"
	echo "$line" >> "$BRINGUP_LOG"
}

{
	printf '\n## S1 session %s, mode %s\n\n' "$(date '+%Y-%m-%d %H:%M:%S %Z')" "$MODE"
	printf -- '- udev monitor log: `%s`\n' "${UDEV_LOG#"$ROOT"/}"
	printf -- '- Times: wall clock. "t+" is the time since the device was first seen in sysfs.\n\n'
	printf '```text\n'
} >> "$BRINGUP_LOG"

UDEV_PID=""
WATCH_PID=""

cleanup() {
	[[ -n "$WATCH_PID" ]] && kill "$WATCH_PID" 2>/dev/null && wait "$WATCH_PID" 2>/dev/null
	if [[ -n "$UDEV_PID" ]]; then
		kill "$UDEV_PID" 2>/dev/null
		wait "$UDEV_PID" 2>/dev/null
	fi
	log "session end"
	printf '```\n' >> "$BRINGUP_LOG"
	rm -rf "$TMPD"
}
trap cleanup EXIT
trap 'log "stopped by a signal"; exit 130' INT TERM

# Run one command. Log the command line, each output line and the exit code.
# The output is also in $TMPD/last.out. Return the exit code.
run_cmd() {
	log "\$ $*"
	"$@" > "$TMPD/last.out" 2>&1
	local rc=$?
	local l
	while IFS= read -r l; do
		log "  | $l"
	done < "$TMPD/last.out"
	log "  exit code $rc ($(rel))"
	return $rc
}

# Run a command again while it fails with an access or "not found" message
# and the time is not over. udev can set the access rights a short time
# after the device is in sysfs.
#   run_retry SECONDS PATTERN COMMAND...
run_retry() {
	local secs=$1 pat=$2
	shift 2
	local end=$(( $(now_us) + secs * 1000000 ))
	local n=1 rc
	while true; do
		log "attempt $n"
		run_cmd "$@"
		rc=$?
		(( rc == 0 )) && return 0
		grep -qiE "$pat" "$TMPD/last.out" || return $rc
		(( $(now_us) >= end )) && return $rc
		sleep 0.2
		n=$(( n + 1 ))
	done
}

WCHISP_RETRY_PAT='No WCH ISP USB device found|Failed to open USB device|Access denied|permission|udev rules'

# ---------------------------------------------------------------- sysfs

# Print "name vid:pid product" for each USB device in sysfs.
scan_usb() {
	local d v p prod
	for d in "$SYSFS_USB"/*; do
		[[ -r "$d/idVendor" ]] || continue
		{ read -r v < "$d/idVendor"; read -r p < "$d/idProduct"; } 2>/dev/null || continue
		prod=""
		[[ -r "$d/product" ]] && { read -r prod < "$d/product"; } 2>/dev/null
		echo "${d##*/} $v:$p $prod"
	done
}

# Print the first device line that has one of the IDs. If PRODUCT is not
# empty, the product string must be equal to it.
#   find_dev PRODUCT ID...
find_dev() {
	local want_prod=$1
	shift
	local name id prod want
	while read -r name id prod; do
		for want in "$@"; do
			if [[ "$id" == "$want" ]] && { [[ -z "$want_prod" ]] || [[ "$prod" == "$want_prod" ]]; }; then
				echo "$name $id $prod"
				return 0
			fi
		done
	done < <(scan_usb)
	return 1
}

# Background watcher: poll sysfs every 0.1 s and log each device that comes
# or goes. When the target device goes, write the time to $TMPD/removed.
start_watcher() {
	local target=$1
	(
		declare -A prev=() cur=()
		local name id prod k
		while read -r name id prod; do prev[$name]="$id $prod"; done < <(scan_usb)
		while true; do
			sleep 0.1
			cur=()
			while read -r name id prod; do cur[$name]="$id $prod"; done < <(scan_usb)
			for k in "${!cur[@]}"; do
				if [[ -z "${prev[$k]+x}" ]]; then
					log "bus: add $k ${cur[$k]} ($(rel))"
				fi
			done
			for k in "${!prev[@]}"; do
				if [[ -z "${cur[$k]+x}" ]]; then
					log "bus: remove $k ${prev[$k]} ($(rel))"
					if [[ "$k" == "$target" && ! -f "$TMPD/removed" ]]; then
						echo "$(now_us)" > "$TMPD/removed"
					fi
				fi
			done
			prev=()
			for k in "${!cur[@]}"; do prev[$k]=${cur[$k]}; done
		done
	) &
	WATCH_PID=$!
}

# Log if the target is still on the bus, or when it left.
report_target() {
	if [[ -f "$TMPD/removed" ]]; then
		local r
		read -r r < "$TMPD/removed"
		log "RESULT: $1 left the bus $(fmt_s $(( r - REF_US ))) s after add"
	else
		log "RESULT: $1 is still on the bus at $(rel)"
	fi
}

# ---------------------------------------------------------------- pre-checks

log "mode $MODE, timeout $TIMEOUT_S s, host $(uname -n)"

if [[ "$MODE" != "wait-app" ]]; then
	if [[ ! -x "$WCHISP" ]]; then
		log "ERROR: wchisp not found: $WCHISP"
		exit 2
	fi
	log "wchisp: $WCHISP ($("$WCHISP" --version 2>&1))"
fi

if [[ ! -f "$UDEV_RULE" ]]; then
	if [[ "${S1_SKIP_RULE_CHECK:-0}" == 1 ]]; then
		log "WARNING: $UDEV_RULE is not installed (check skipped by S1_SKIP_RULE_CHECK=1)"
	else
		log "ERROR: $UDEV_RULE is not installed. wchisp needs it for access, and ModemManager needs it for U12. Owner: run plan S0 step 8 first."
		exit 2
	fi
fi

BOOT_METHOD=${S1_BOOT_METHOD:-1}
EXPECT_V=""
if [[ "$MODE" == "flash" || "$MODE" == "jump-flash" ]]; then
	log "build before the wait (make flash-boot does not build), BOOT_METHOD=$BOOT_METHOD"
	if ! run_cmd make -C "$BRINGUP_DIR" BOOT_METHOD="$BOOT_METHOD"; then
		log "ERROR: build failed"
		exit 2
	fi
	if [[ ! -f "$BRINGUP_DIR/bringup.bin" ]]; then
		log "ERROR: $BRINGUP_DIR/bringup.bin is missing"
		exit 2
	fi
	EXPECT_V=$(grep -ao 'BRINGUP [^[:cntrl:]]*' "$BRINGUP_DIR/bringup.bin" | head -n1)
	log "bringup.bin: $(stat -c %s "$BRINGUP_DIR/bringup.bin") bytes, reply line in binary: $EXPECT_V, $(grep -ao 'BOOTLOADER method=[0-9]' "$BRINGUP_DIR/bringup.bin" | head -n1)"
fi

# After a flash: wait for the firmware, send "v" and compare the reply with
# the line in the new binary.
check_new_app() {
	local app end
	log "wait up to $WATCH_S s for the firmware ($APP_ID \"$APP_PRODUCT\")"
	end=$(( $(now_us) + WATCH_S * 1000000 ))
	while (( $(now_us) < end )); do
		app=$(find_dev "$APP_PRODUCT" "$APP_ID") && break
		app=""
		sleep 0.1
	done
	if [[ -z "$app" ]]; then
		log "RESULT: firmware is not on the bus after $WATCH_S s."
		return 1
	fi
	log "firmware on the bus: $app ($(rel))"
	run_retry 5 'no board found|Permission denied|No such file' "$PDLOG" --cmd v
	if grep -qxF "$EXPECT_V" "$TMPD/last.out"; then
		log "RESULT: PASS. The firmware answers with the new build: $EXPECT_V"
		return 0
	fi
	log "RESULT: FAIL. The v reply is not the new build line ($EXPECT_V)."
	return 1
}

# ---------------------------------------------------------------- udev monitor

stdbuf -oL udevadm monitor --kernel --udev --subsystem-match=usb \
	> >(ts '%Y-%m-%dT%H:%M:%.S' > "$UDEV_LOG") 2>&1 &
UDEV_PID=$!
sleep 0.3
if ! kill -0 "$UDEV_PID" 2>/dev/null; then
	log "ERROR: udevadm monitor did not start"
	UDEV_PID=""
	exit 2
fi
log "udevadm monitor runs (pid $UDEV_PID), log ${UDEV_LOG#"$ROOT"/}"

# ---------------------------------------------------------------- wait

if [[ "$MODE" == "jump-flash" ]]; then
	WANT_PROD=$APP_PRODUCT
	WANT_IDS=("$APP_ID")
	log "no owner action: the firmware must be on the bus."
	if B=$(find_dev "" "${BOOT_IDS[@]}"); then
		log "ERROR: a bootloader is already on the bus ($B). Stop."
		exit 2
	fi
elif [[ "$MODE" == "wait-app" ]]; then
	WANT_PROD=$APP_PRODUCT
	WANT_IDS=("$APP_ID")
	log "OWNER: connect the board WITHOUT BOOT (or let it restart after the flash)."
else
	WANT_PROD=""
	WANT_IDS=("${BOOT_IDS[@]}")
	log "OWNER: disconnect the board. Hold BOOT. Connect it. Release BOOT."
fi
log "waiting up to $TIMEOUT_S s for ${WANT_IDS[*]}${WANT_PROD:+ \"$WANT_PROD\"}"

REF_US=""
REF_GUESS=0
if DEV=$(find_dev "$WANT_PROD" "${WANT_IDS[@]}"); then
	# The device was connected before the script started. Use the kernel
	# connect time (power/connected_duration, in ms) as the add time.
	cd_ms=""
	{ read -r cd_ms < "$SYSFS_USB/${DEV%% *}/power/connected_duration"; } 2>/dev/null
	if [[ "$cd_ms" =~ ^[0-9]+$ ]]; then
		REF_US=$(( $(now_us) - cd_ms * 1000 ))
		log "device present at start: $DEV, connected $(fmt_s $(( cd_ms * 1000 ))) s ago (power/connected_duration). t+ counts from the connect time."
	else
		REF_US=$(now_us)
		REF_GUESS=1
		log "device present at start: $DEV. No connected_duration, so the add time is not known. t+ counts from now."
	fi
else
	END_US=$(( $(now_us) + TIMEOUT_S * 1000000 ))
	while true; do
		sleep 0.1
		if DEV=$(find_dev "$WANT_PROD" "${WANT_IDS[@]}"); then
			REF_US=$(now_us)
			log "add: $DEV (t+0.000)"
			break
		fi
		if (( $(now_us) >= END_US )); then
			log "TIMEOUT: no ${WANT_IDS[*]} after $TIMEOUT_S s. No command was run."
			exit 3
		fi
	done
fi
DEV_NAME=${DEV%% *}
DEVPATH=$(readlink -f "$SYSFS_USB/$DEV_NAME")
log "sysfs path: $DEVPATH"
start_watcher "$DEV_NAME"

# ---------------------------------------------------------------- actions

case "$MODE" in
passive)
	log "no command is sent. Watch for $WATCH_S s."
	end=$(( REF_US + WATCH_S * 1000000 ))
	while (( $(now_us) < end )); do sleep 0.1; done
	report_target "bootloader"
	;;

info)
	run_retry 3 "$WCHISP_RETRY_PAT" "$WCHISP" info
	for i in $(seq 1 30); do
		next=$(( REF_US + i * 1000000 ))
		while (( $(now_us) < next )); do sleep 0.05; done
		log "poll $i/30"
		run_cmd "$WCHISP" info
	done
	report_target "bootloader"
	;;

unprotect)
	run_retry 3 "$WCHISP_RETRY_PAT" "$WCHISP" config reset
	run_cmd "$WCHISP" info
	log "NEXT (plan S1 step 2.3-2.4): OWNER power cycles with BOOT held; then run mode info and check RDPR."
	report_target "bootloader"
	;;

flash)
	if run_retry 3 "$WCHISP_RETRY_PAT" "$WCHISP" info; then
		run_cmd make -C "$BRINGUP_DIR" flash-boot WCHISP="$WCHISP"
	else
		log "ERROR: wchisp info failed. flash-boot was not run."
	fi
	report_target "bootloader"
	check_new_app || log "OWNER: if the firmware is not on the bus, disconnect and connect without BOOT, then run mode wait-app."
	;;

jump-flash)
	# pdlog sends "bootloader" and waits until a bootloader ID is in sysfs.
	if run_cmd "$PDLOG" bootloader --yes; then
		B=$(find_dev "" "${BOOT_IDS[@]}")
		log "bootloader on the bus: $B ($(rel))"
		if run_retry 3 "$WCHISP_RETRY_PAT" make -C "$BRINGUP_DIR" flash-boot WCHISP="$WCHISP"; then
			check_new_app
		else
			log "RESULT: FAIL. flash-boot failed. OWNER: hold BOOT and reconnect; then run mode flash."
		fi
	else
		log "RESULT: FAIL. The bootloader did not appear (BOOT_METHOD=$BOOT_METHOD). Next: build with S1_BOOT_METHOD=2 and flash it with the BOOT button."
	fi
	;;

wait-app)
	# Find the tty name in sysfs (interface 0 of the device). No /dev glob.
	TTY=""
	end=$(( $(now_us) + 5000000 ))
	while (( $(now_us) < end )); do
		for t in "$SYSFS_USB/$DEV_NAME/$DEV_NAME:1.0/tty/"ttyACM*; do
			[[ -e "$t" ]] && TTY=${t##*/} && break 2
		done
		sleep 0.1
	done
	if [[ -z "$TTY" ]]; then
		log "ERROR: no ttyACM under $SYSFS_USB/$DEV_NAME after 5 s"
	else
		log "tty: $TTY ($(rel))"
		# Read the udev database only. This does not open the port.
		run_cmd sh -c "udevadm info --query=property --path=/sys/class/tty/$TTY | grep -E '^(ID_MM_|ID_VENDOR_ID|ID_MODEL_ID|ID_MODEL=|ID_USB_INTERFACES)'"
	fi
	# The tty can exist before udev gives it the group dialout.
	run_retry 5 'no board found|Permission denied|No such file' "$PDLOG" --cmd v
	end=$(( REF_US + MM_DELAY_S * 1000000 ))
	log "wait until t+$MM_DELAY_S s before the ModemManager checks"
	while (( $(now_us) < end )); do sleep 0.2; done
	run_cmd mmcli -L
	if (( REF_GUESS )); then
		since="-2min"
		log "journal window: since $since. This is a guess, because the add time is not known."
	else
		since="@$(( REF_US / 1000000 - 5 ))"
		log "journal window: since t-5 s ($since)"
	fi
	run_cmd journalctl -u ModemManager --since "$since" --no-pager -o short-precise
	if grep -qF -e "$DEVPATH" ${TTY:+-e "$TTY"} "$TMPD/last.out"; then
		log "RESULT: ModemManager log names this device ($DEVPATH${TTY:+ or $TTY}). Check the lines above."
	else
		log "RESULT: ModemManager log in the window does not name $DEVPATH${TTY:+ or $TTY}."
	fi
	report_target "firmware"
	;;
esac

exit 0
