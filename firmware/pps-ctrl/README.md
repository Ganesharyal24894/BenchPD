# pps-ctrl

USB PD PPS sink firmware for the WeAct CH32X035F8U6 board. The board asks
the charger for a PPS voltage and current limit. You control it from the
WCH-LinkE debug terminal.

Contract: `notes/pps-control/requirements.md`. Design notes:
`notes/pps-control/impl-notes.md`.

## What it does

- At plug-in, the board requests the fixed 5 V PDO 1. It never requests a
  fixed PDO above 5 V.
- A `set` command requests a PPS APDO with your voltage and current limit.
- In PPS mode, the board sends the same Request each 5 s (keep-alive).
- After a Hard Reset or a restart, the output goes back to 5 V.

## Build

You need the xPack RISC-V GCC in
`~/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1/` (as for
`firmware/pd-detect/`).

```
cd firmware/pps-ctrl
make          # build and run the checks; no flash
make test     # host tests, no board
```

`make` fails if a check fails:
- The project files compile with `-Wall -Wextra -Werror`.
- `check_pps.sh`: no write to `AFIO->PCFR1`, no sleep instruction, no
  `usbd.c`, and no blocking ch32fun print function in the ELF. It reads
  all source folders except `test/`. It also checks the layer include
  rules (see Folders).
- `main.bin` is at most 32 KB.

`make test` builds one host binary per layer (`test/test_host_lib`,
`test_host_pd_msg`, `test_host_pps_limits`, `test_host_cmd`,
`test_host_sink`). Each binary links only the sources of its layers.

## Folders

| Folder or file | Content | May include |
|---|---|---|
| `main.c` | Start-up and main loop; connects the modules. | all layers, `ch32fun.h` |
| `funconfig.h` | ch32fun options. It must stay in this folder. | - |
| `src/lib/` | Small helpers: CRC-32, text output ring, text port types. | C headers only (`out.c` also `ch32fun.h`) |
| `src/pd/` | USB PD logic: messages, set-point limits, PHY port (`pd_phy.h`), sink policy engine. No hardware access. | `lib/`, `pd/` |
| `src/app/` | User control: command parser, control API (`ctl`), caps and status text (`report`), console. No hardware access. | `lib/`, `pd/`, `app/` |
| `src/board/` | Hardware access: reset flags, USBPD PHY and interrupt, SDI terminal link. | `lib/`, `pd/`, `board/`, `ch32fun.h` |
| `test/` | Host tests, test helpers and the PHY stub (`test/fakes/`). | `lib/`, `pd/`, `app/`, `test/` |

Includes use the layer prefix, for example `#include "pd/pd_msg.h"`.

Build option `PPS_V_FLOOR_MV`: the lowest PPS voltage in mV. The default
is 0, which means the APDO minimum. With SB1 open, use 4000:

```
make PPS_V_FLOOR_MV=4000
```

## Connect the WCH-LinkE

| WCH-LinkE | Board |
|---|---|
| SWDIO (DIO) | PC18 |
| SWCLK (CLK) | PC19 |
| GND | GND |

Do not connect the WCH-LinkE 3V3 or 5V pins. The board gets its power from
the USB-C charger only.

## Flash

1. Connect the board to the charger.
2. Connect the WCH-LinkE as in the table above.
3. Run `make flash`.

`make flash` runs the checks, then
`../ch32fun/minichlink/minichlink -w main.bin flash -b`. The chip restarts
after the write. During the write the chip is halted and sends no
keep-alive. A charger in PPS mode then sends a Hard Reset, and VBUS goes to
0 V and back to 5 V.

## Terminal

```
make terminal      # or: ../ch32fun/minichlink/minichlink -T
```

`make terminal` restarts the chip and the output goes back to 5 V;
`make attach` attaches without a restart.

The terminal start restarts the chip (minichlink `-T` does a reboot). The
output then goes back to 5 V: about 0.6 s after the restart the board sends
a Soft_Reset, the charger sends its capabilities again, and the board
requests 5 V.

The terminal does not show the keys that you type. The board shows each
command line after you push Enter (`> set 9.00 1.50`).

## Commands

| Command | Action |
|---|---|
| `set <V> <A>` | PPS voltage and current limit, for example `set 9.00 1.50`. |
| `5v` | Back to the fixed 5 V PDO 1. |
| `status` | PDOs, contract, set point, counts, reset reason of this boot. |
| `caps` | Decoded PDO list with the allowed set ranges. |
| `help` | Command list. |

`set` rounds the voltage to 20 mV and the current to 50 mA (nearest step,
half step up). Then it chooses a PPS APDO that covers both values. If two
APDOs cover them, it uses the one with the lower maximum voltage.

Replies:
- `OK request PPS APDO<n> <V> <A>`: the Request goes out. `PD: PS_RDY.
  Contract: ...` follows when the charger has changed the output.
- `REFUSED ...`: no Request goes out. VBUS does not change.
- `PD: Reject. Contract stays: ...`: the charger refused. VBUS does not
  change.

## Limits

- Voltage: the APDO minimum (or `PPS_V_FLOOR_MV`, if higher) to the APDO
  maximum, in 20 mV steps.
- Current limit: 1.00 A to the APDO maximum, in 50 mA steps.
- Only PPS APDOs that the charger offers. Only fixed PDO 1 (5 V).
- With SB1 open, keep VBUS at 4.0 V or more (research.md P4). Below that,
  the MCU supply can fall below 3.0 V, the keep-alive stops and the charger
  resets.
- Connect the load to P1 pin 1 (VBUS) and GND, not to P1 pin 2 (VCC).
- The `status` counts start at 0 after each restart. A Hard Reset takes
  VBUS to 0 V, so the board restarts and the counts are lost. The reset
  reason shows `POR` after such a restart.
- No PD 2.0 PPS: a PD 2.0 charger has no APDOs.
- The firmware works the same with or without the WCH-LinkE. With no
  debugger, the text stays in a 2 KB RAM buffer. When the buffer is full,
  new text is dropped (`status` shows the count as `out_dropped`).

## Third-party notices

`src/lib/font5x7.c` holds the 5x7 text font of the Adafruit GFX Library
(`src/glcdfont.c`, characters 32-126, commit
2f0b8dfb1ac8f1d8efefe6eca3d9b04dd8df4cf3). Its licence:

```
Software License Agreement (BSD License)

Copyright (c) 2012 Adafruit Industries.  All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

- Redistributions of source code must retain the above copyright notice,
  this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```
