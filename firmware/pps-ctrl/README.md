# pps-ctrl

USB PD PPS sink firmware for the WeAct CH32X035F8U6 board. The board asks
the charger for a PPS voltage and current limit. You control it from the
WCH-LinkE debug terminal or from the control panel (display and a rotary
encoder with a push switch).

Contract: `notes/pps-control/requirements.md`. Design notes:
`notes/pps-control/impl-notes.md`.

## What it does

- At plug-in, the board requests the fixed 5 V PDO 1. A press on a Scan
  charger row requests that profile: a fixed PDO at its listed voltage and
  current, or a PPS profile at its minimum voltage and its listed current.
- A `set` command requests a PPS APDO with your voltage and current limit.
- In PPS mode, the board sends the same Request each 5 s (keep-alive).
- After a Hard Reset or a restart, the output goes back to 5 V.
- The control panel shows the set point, the contract and the charger
  range, and sets V and I with the encoder (see "Control panel").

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
- `main.bin` is at most 40 KB (the settings pages start at 62976).

`make test` builds one host binary per layer (`test/test_host_lib`,
`test_host_pd_msg`, `test_host_pps_limits`, `test_host_cmd`,
`test_host_sink`, `test_host_keys`, `test_host_panel`,
`test_host_settings`). Each binary links only the sources of its layers.
Some run a second time with other build values (voltage floor 4000 mV;
other counts per click of the encoder).

## Folders

| Folder or file | Content | May include |
|---|---|---|
| `main.c` | Start-up and main loop; connects the modules. | all layers, `ch32fun.h` |
| `funconfig.h` | ch32fun options. It must stay in this folder. | - |
| `src/lib/` | Small helpers: CRC-32, text output ring, text port types, framebuffer (`gfx`) and 5x7 font. | C headers only (`out.c` also `ch32fun.h`) |
| `src/pd/` | USB PD logic: messages, set-point limits, PHY port (`pd_phy.h`), sink policy engine. No hardware access. | `lib/`, `pd/` |
| `src/app/` | User control: command parser, control API (`ctl`), caps and status text (`report`), console, encoder events (`keys`), panel screens (`panel`, `view`). No hardware access. | `lib/`, `pd/`, `app/` |
| `src/board/` | Hardware access: reset flags and service mode, USBPD PHY and interrupt, SDI terminal link, UART, bit-bang I2C, SSD1306 display, rotary encoder (TIM2), flash pages. | `lib/`, `pd/`, `board/`, `ch32fun.h` |
| `test/` | Host tests, test helpers and the PHY stub (`test/fakes/`). | `lib/`, `pd/`, `app/`, `test/`, `board/display.h`, `board/i2c_bb.h` |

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

## Control panel

Parts: an SSD1306 128x64 OLED module on I2C (address 0x3C or 0x3D) and a
rotary encoder with a push switch.

| Part | Board pin |
|---|---|
| OLED SDA | PB1 (P2-10) |
| OLED SCL | PB3 (P2-9) |
| OLED VCC | 3V3 |
| OLED GND | GND |
| Encoder A | PA0 |
| Encoder B | PA1 |
| Encoder switch | PA5 to GND |
| Encoder common | GND |

The OLED module must have its own pull-ups on SDA and SCL (to 3.3 V). The
firmware never drives these lines high. The encoder uses the internal
pull-ups on A, B and the switch; TIM2 counts A and B. If the encoder module
has its own pull-ups, connect them to 3.3 V, not to 5 V (the pin limit is
VDD + 0.3 V). With no display, the firmware works as before and looks for
the display again: each 50 ms in the first second, then each 2 s.

At start the display draws the BenchPD badge for 2.1 s, then the home
screen. Hold the knob while power comes on for a developer start. The
display then draws the badge, then Developer Mode for 1 s, then home. SDI
stays on for that boot. A turn or a press during the badge or Developer
Mode does nothing. The 5 s menu-hide time and the 60 s dim time start when
home appears. The drawing does not delay the PD start or the 5 V request.

Encoder (a hold is 0.7 s and acts at 0.7 s, not at the release):
- Home: one click right = next menu item, left = previous item (Scan
  charger, Set V/I, Limits, Presets, Readback); both wrap. Press = open
  the item.
- Lists (Set V/I, Limits, the scan list, Presets, the preset actions,
  Readback): right = the pointer down (next row), left = the pointer up
  (previous row); the pointer wraps at the ends. Hold = home (from the
  preset actions: back to the Presets list).
- Set V/I and Limits: press on a value = edit it (the value shows in a
  white box). In edit mode, one click = 100 mV or 50 mA up (right) or down
  (left), with no acceleration. Press = save at once. With no press, the
  value is sent 3 s after the last click. On Set V/I, a bar above the range
  line fills for those 3 s when the new value will be sent. Hold = cancel:
  nothing is sent or saved and the old value shows again. A Set V/I value
  that ends at its start value sends nothing and shows no bar. A save sends
  only the edited value. The other
  one is the value in force at that time, so a `set`, `5v` or preset during
  the edit stays. If the new voltage does not allow the present current, the
  current goes down.
- A turn while the knob is pressed does nothing.
- Limits: a press on the first row switches the limits on or off at
  once. The rows min V, max V and max I set the user limits (100 mV and
  50 mA steps; min V is not above max V). The bottom line shows the
  charger range with no floor and no limits. A fixed profile whose
  voltage is outside the new limits is cut to the new limit. Fixed 5 V
  stays.
- Scan charger: asks the charger for its PDOs and shows them. A press on
  a row requests that profile. With the limits on, a voltage below min V
  or above max V, or a current above max I, shows a note and sends
  nothing. An accepted row shows `PD profile was set to` and the voltage
  and current. `ok` is a white box. A press on it closes the note and
  the list stays. The row that is already the contract sends nothing.
- Presets: 10 slots (defaults: 3.30 V, 4.20 V, 5.00 V and 12.00 V at
  1.00 A; slots 5-10 empty). `n/a` marks a slot that the charger or the
  user limits do not allow now. A press on a slot opens its actions:
  `Use` requests the slot (the same checks as `set`; no silent change of
  the values), then home shows the contract; a refusal shows in the bottom
  line for 3 s. `Save` stores the present set point in the slot (at fixed
  5 V: 5.00 V / 1.00 A); the bottom line shows that value.
- Readback: `Show on home` on or off (saved); `Check` asks the charger
  for its PPS status (Get_PPS_Status) once and shows which values it
  gives (V, I, the current limit flag CL). With `Show on home` on, home
  asks once per second and shows the measured V and I with an `M` tag
  (`CL` when the charger is in current limit) if the charger gives both.
  Else home shows the set point. A charger that does not give the values
  is asked only once.
- Full-screen home: 5 s after the last turn or press on home (or after the
  entry to home) the menu row hides and home uses the whole screen with
  taller digits. The first turn or press while the row is hidden only shows
  it.
- Dim: after 60 s with no turn or press the display dims. The first turn or
  press while dimmed only wakes it. (The rest of that turn does nothing: a
  new turn starts after 0.25 s with no click.) A Hard Reset, a Reject from
  the charger and `REFUSED` on home wake it too.

User limits: when they are on, the board never requests a PPS set point
outside them (from the panel, the terminal or after new charger
capabilities). A lowered limit moves the present set point inside at
once. Fixed 5 V is not limited. If nothing of the charger range is left,
the board goes to fixed 5 V. Home then shows the cut range and an `L`
tag. The limits, the presets and the `Show on home` switch are saved in
the last 2 flash pages (0x0800F600 and 0x0800F700, record v2) and loaded
at each start; with no saved data the limits are off and the presets have
the defaults. A v1 record of an older image still loads (the limits;
presets get the defaults); the first change writes v2. Downgrade: an
older image reads a v2 record as not valid. It loads an older v1 page if
one is there, else the limits are off; its next save can overwrite the
presets.

A set point from the terminal (`set`, `5v`) also shows on the display.

## Service mode and the UART

The debug header P3 has two uses. The firmware chooses one at each reset:

- Normal mode (knob not pressed): the firmware turns SDI off and uses the
  header as a UART (USART3, 115200 8N1): TX = PC18 (P3-4), RX = PC19
  (P3-3), GND = P3-2. Connect a 3.3 V USB-TTL adapter: adapter TX to P3-3,
  adapter RX to P3-4, GND to P3-2, no 3V3 wire. The shell runs there,
  with the same commands and replies as the SDI terminal. The board
  echoes what you type (CR as a new line, backspace as `\b \b`), so a
  plain serial terminal shows it; the reply then repeats the line as
  `> <line>`.
  Shell rule: send one command line at a time and wait for its reply
  before the next line. While a line waits to run, the board drops new
  input; a long reply can fill the 2 KB text buffer.
- Service mode: press the knob (PA5) while the board starts. SDI stays on
  for that boot: WCH-LinkE flashing, debugging and the SDI terminal as
  before.

These restart the chip, so press the knob for them when SDI must stay on:
`make flash` (`-b`), `make terminal` (`-T`), and a Hard Reset that takes
VBUS away. `make attach` (`-kT`) does not restart the chip.

Never connect the WCH-LinkE SDI wires and the UART adapter wires at the
same time: in normal mode PC18 is a push-pull UART output.

Recovery with no SDI: `make flash-usb` (USB ISP bootloader, wchisp).
Disconnect the charger, hold BOOT (K1), connect the laptop USB cable, and
run `make flash-usb` within about 9 s.

## Flash

1. Connect the board to the charger.
2. Connect the WCH-LinkE as in the table above.
3. Run `make flash`.

`make flash` runs the checks, then
`../ch32fun/minichlink/minichlink -w main.bin flash -b`. The chip restarts
after the write. During the write the chip is halted and sends no
keep-alive. A charger in PPS mode then sends a Hard Reset, and VBUS goes to
0 V and back to 5 V.

## Measure the encoder

The encoder of this board gives 2 counts per click, right counts up, and it
rests where A equals B (measured 2026-12-16). For another encoder type,
measure again. The values are two definitions in `src/app/keys.h`:
`KEYS_KNOB_COUNTS` and `KEYS_KNOB_DIR`.

`make probe` builds `probe.bin`: the same firmware with SDI always on and
these extra lines on the SDI terminal. `main.bin` never has this code.

```
KNOB boot PA5=not pressed (normal image: SDI off) reset=0x08000000
KNOB t=5210 raw=2 total=2 step=2 clicks=1 sw=up
KNOB t=6032 press
KNOB t=8120 hold
```

`raw` is the TIM2 counter (`raw` modulo 4 is the phase of A and B, see
`src/board/encoder.h`), `total` the counts since the start, `step` the
counts since the last line, `clicks` the clicks that the firmware found
(right is positive), `sw` the switch level and `t` the time in ms. The
`boot` line shows how the firmware read the switch at this reset (service
mode), with the same code as the normal image. A line comes when the knob
has been still for 0.1 s.

1. Press the knob, start the board with it pressed (service mode), and
   release it when the screen shows.
2. `make flash-probe`, then `make attach`.
3. Turn right 10 clicks, slowly. `total` changes by 10 times the counts per
   click. If it goes down, set `KEYS_KNOB_DIR` to -1.
4. Set `KEYS_KNOB_COUNTS`, run `make test`, build and flash `main.bin`.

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
| `limit` | User limits and the range now. |
| `limit on`, `limit off` | Switch the user limits on or off (saved in flash). |
| `limit <minV> <maxV> <maxA>` | Set the user limits, for example `limit 4.00 12.00 2.00` (the switch stays). min V rounds up to 20 mV, max V and max A round down to 20 mV and 50 mA. |
| `preset` | The 10 presets (`PRESET 4 12.00V 1.00A n/a`, `PRESET 5 --`) and the flash state. |
| `preset use <n>` | Request preset n (1-10), with the replies of `set`. |
| `preset save <n>` | Store the present set point in preset n (at fixed 5 V: 5.00 V / 1.00 A). |
| `readback` | The `Show on home` switch, the last check result and, with fresh data, `MEASURED <V> <A> CV` (or `CL`). |
| `readback on`, `readback off` | Switch `Show on home` (saved); `on` also starts a check. |
| `readback check` | One Get_PPS_Status; a `CHECK ...` line follows when it ends. |

`set` rounds the voltage to 20 mV and the current to 50 mA (nearest step,
half step up). Then it chooses a PPS APDO that covers both values. If two
APDOs cover them, it uses the one with the lower maximum voltage.

Replies:
- `OK request PPS APDO<n> <V> <A>`: the Request goes out. `PD: PS_RDY.
  Contract: ...` follows when the charger has changed the output.
- `OK already PPS APDO<n> <V> <A>. No Request sent.`: the set point is
  the present contract.
- `REFUSED ...`: no Request goes out. VBUS does not change. A set point
  outside the user limits gives `REFUSED ...: outside the user limits ...`.
- `PD: Reject. Contract stays: ...`: the charger refused. VBUS does not
  change.

## Limits

- Voltage: the APDO minimum (or `PPS_V_FLOOR_MV`, if higher) to the APDO
  maximum, in 20 mV steps. The board image uses no voltage floor. A minimum
  such as 4.0 V is a user limit (`limit`), set when it is needed.
- Current limit: 1.00 A to the APDO maximum, in 50 mA steps.
- A `set` command uses only PPS APDOs. A scan row can also request a
  fixed PDO at its listed voltage. Boot still requests fixed PDO 1 (5 V).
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
