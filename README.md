# BenchPD

<p align="center">
  <img src="logo.png" width="200" alt="BenchPD">
</p>

Turn a USB-C PPS charger into a programmable bench supply.

BenchPD is firmware for a small WeAct CH32X035F8U6 board. The board acts as a
USB Power Delivery (PD) sink. It asks the charger for the voltage and the
current limit that you choose. The charger does the power conversion.

<!-- TODO: photo of the board connected to a charger and a meter -->
<!-- TODO: demo GIF of a `set` command and the meter reading -->

- Set the voltage in 20 mV steps.
- Set the current limit in 50 mA steps.
- Use any range that your charger offers as a PPS APDO.
- Control it from a control panel (an OLED and a rotary encoder with a push
  switch) or from a text shell.
- Open source (MIT).

## Warning

The board has no output switch and no protection circuit. The voltage of the
charger goes straight to your load. The board does not measure the output.
Set a safe voltage and current limit before you connect a load. Use a load
that accepts the full range of the charger.

## Hardware needed

- A WeAct CH32X035F8U6 board. <!-- TODO: link to the board and its price -->
- A USB-C charger that supports PD 3.0 with PPS (Programmable Power
  Supply). The charger must offer at least one PPS APDO. A PD 2.0 charger
  has no APDOs and does not work.
- A WCH-LinkE programmer. You use it to flash the board and for service
  mode.
- An SSD1306 128x64 OLED module (I2C) and a rotary encoder with a push
  switch. Pins are in `firmware/pps-ctrl/README.md`.
- Optional, for the UART shell: a 3.3 V USB-to-serial adapter.
- A USB-C cable and wires for the load.
- A multimeter, to check the output.

<!-- TODO: bill of materials with part numbers and prices -->
<!-- TODO: wiring diagram (board, WCH-LinkE, load) -->

## Status

Firmware version 0.1.1 (`firmware/pps-ctrl`).

Works and verified on the bench, with one PPS charger:
- At plug-in, the board requests the fixed 5 V PDO 1. It never requests a
  fixed PDO above 5 V.
- The `set` command requests a PPS APDO. A meter on VBUS showed the correct
  voltage for each set point (no load, firmware 0.1.0).
- The `5v`, `status`, `caps` and `help` commands work.
- A set point that the charger cannot give is refused, and no Request goes
  out.
- A 9.00 V, 1.50 A set point stayed for about 5 minutes. The board sent 12
  keep-alive Requests per minute. The charger sent no Hard Reset.
- The firmware image (`main.bin`) is 35276 bytes with the default build.
  The build limit is 40960 bytes.

Control (branch `feature/control-panel`, not merged):
- Control is an SSD1306 128x64 OLED and a rotary encoder with a push
  switch. The panel has these items: Scan charger, Set V/I, Limits, Presets
  and Readback. The same commands work in the text shell.
- A UART shell exists in the firmware. In normal boot, it runs on the debug
  header P3 (115200 8N1). The UART bench test is not done.
- Flash and service mode still use a WCH-LinkE. Hold the knob at power-up
  for service mode. Then SDI stays on. Without the knob held, the firmware
  turns SDI off and uses P3 as a UART.
- The image on the board was built with `PPS_V_FLOOR_MV=4000` (pause note of
  2026-12-16).

Still open:
- The UART bench test.
- Voltage steps checked with a meter on the new image.
- A hold of the knob that cancels a changed value.

Not available yet:
- Output measurement.
- An output switch.

Not yet verified on the bench:
- Set points under load.
- Operation with the WCH-LinkE physically unplugged.

The charger used for the bench tests offers these PDOs: fixed 5 V 3 A, fixed
9 V 3 A, fixed 12 V 2.5 A, PPS 3.3 to 5.9 V 3 A and PPS 3.3 to 11 V 2.75 A.

Voltage floor: the source default of `PPS_V_FLOOR_MV` is 0. This means the
APDO minimum. The image on the board uses `PPS_V_FLOOR_MV=4000`. The owner
keeps the floor at 4.0 V for now, although SB1 is closed on this board.

## Quick start

You need a Linux host, make and a C toolchain for the host tests.

1. Install the xPack RISC-V GCC 15.2.0-1 in
   `~/toolchains/xpack-riscv-none-elf-gcc-15.2.0-1/`.
2. Build the firmware and run the checks. No flash happens.
   ```
   cd firmware/pps-ctrl
   make
   ```
3. Connect the WCH-LinkE to the board. Hold the knob while the board
   starts (service mode), so that SDI stays on:

   | WCH-LinkE | Board |
   |---|---|
   | SWDIO (DIO) | PC18 |
   | SWCLK (CLK) | PC19 |
   | GND | GND |

   Do not connect the 3V3 or 5V pin of the WCH-LinkE. The board gets its
   power from the USB-C charger only.
4. Connect the board to the charger.
5. Flash the board.
   ```
   make flash
   ```
6. Open the terminal.
   ```
   make terminal
   ```
7. Type a command and push Enter.
   ```
   > caps
   > set 9.00 1.50
   > status
   > 5v
   ```

Notes:
- Flashing halts the chip for a short time. A charger in PPS mode then sends
  a Hard Reset, and VBUS goes to 0 V and back to 5 V.
- `make terminal` restarts the chip, and the output goes back to 5 V. Use
  `make attach` to connect without a restart.
- The terminal does not show the keys that you type. It shows the command
  line when you push Enter.
- Only one program can use the WCH-LinkE at a time. Close an old terminal
  before you flash.
- `make flash` and `make terminal` restart the chip. Hold the knob for each
  restart, or SDI is off and the WCH-LinkE cannot connect.
- Never connect the WCH-LinkE SDI wires and a UART adapter at the same time.
- The UART shell is on P3 in normal boot: TX = PC18 (P3-4), RX = PC19
  (P3-3), GND = P3-2. See `firmware/pps-ctrl/README.md`.

### Commands

| Command | Action |
|---|---|
| `set <V> <A>` | Set the PPS voltage and current limit, for example `set 9.00 1.50`. |
| `5v` | Go back to the fixed 5 V PDO 1. |
| `status` | Show the PDOs, the contract, the set point, the counters and the reset reason. |
| `caps` | Show the PDO list and the allowed set ranges. |
| `help` | Show the command list. |

`set` rounds the voltage to 20 mV and the current to 50 mA. The current
limit starts at 1.00 A.

### Limits

- The voltage range is the APDO minimum to the APDO maximum.
- The current limit is 1.00 A to the APDO maximum.
- With the SB1 board option open, keep VBUS at 4.0 V or more. Below this,
  the supply of the microcontroller can fall too low, the keep-alive stops
  and the charger resets. Build with `make PPS_V_FLOOR_MV=4000` to enforce
  this limit. The default build uses the APDO minimum.
- Connect the load to P1 pin 1 (VBUS) and GND. Do not use P1 pin 2 (VCC).
- After a Hard Reset or a restart, the output goes back to 5 V.

## Repository layout

| Path | Content |
|---|---|
| `firmware/pps-ctrl/` | The BenchPD firmware, its Makefile and its host tests. |
| `firmware/pd-detect/` | Earlier firmware that listens to the PD traffic of a charger. |
| `firmware/bringup/`, `firmware/hwtest/` | Board bring-up and hardware test programs. |
| `firmware/ch32fun/` | Vendored copy of ch32fun (SDK and minichlink). |
| `tools/` | Helper scripts and the udev rules. |
| `notes/`, `refs/` | Project notes and reference material. |

Inside `firmware/pps-ctrl/`:

| Folder | Content |
|---|---|
| `src/lib/` | Small helpers: CRC-32, text output buffer, framebuffer, font. |
| `src/pd/` | PD logic: messages, set-point limits, policy engine. No hardware access. |
| `src/app/` | Command parser, control API, status text, encoder events, panel screens. No hardware access. |
| `src/board/` | Hardware access: PD PHY, reset flags, SDI link, UART, I2C, SSD1306 display, encoder, flash pages. |
| `test/` | Host tests and a PHY stub. |

## Host tests

The host tests run on your computer. They need no board.

```
cd firmware/pps-ctrl
make test
```

The command builds one test program for each layer. It also runs some tests
again with `PPS_V_FLOOR_MV=4000`.

## License

BenchPD is under the MIT License. See `LICENSE`.

The vendored ch32fun in `firmware/ch32fun` keeps its own MIT License in
`firmware/ch32fun/LICENSE`.
