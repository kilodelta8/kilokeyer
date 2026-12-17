# KiloKeyer — Rev 1.0 ESP32-S3 Composite USB-C CW Keyer & Audio Interface

**Author:** John Durham (KD8UFZ)  
**Companion Software:** [`kilodelta8/KiloCW`](https://github.com/kilodelta8/KiloCW) (host-side C++20 DSP & serial driver)

**KiloKeyer** is an open-hardware, RF-hardened, galvanically isolated **ESP32-S3** composite USB-C CW keyer and USB audio interface designed for portable QRP transceivers (such as the **YouKits HB-1B Mk3**) and modern desktop/web CW workflows. A single USB-C cable carries both the **ESP32-S3 TinyUSB composite keyer** (`USBCDC` Serial + `USBHIDKeyboard`) and a **CM108 16-bit/48 kHz USB audio codec** via an internal `FE1.1s` USB 2.0 hub.

---

## Wiring Diagram (Rev 1.0)

![KiloKeyer Rev 1.0 Wiring Diagram](assets/build-diagram.jpeg)

---

## Key Features

- **Single-Cable Composite USB-C Architecture:** An internal decased 4-port `FE1.1s` USB 2.0 hub (`U3`) merges the `ESP32-S3-DevKitC-1` (`U1`, Port 1 via native `GPIO19`/`GPIO20` USB OTG) and a drive-free `CM108` USB audio codec (`U2`, Port 2, 16-bit/48 kHz UAC RX/TX) onto one upstream USB-C host connection.
- **Full Galvanic Isolation & HF RF Hardening:**
  - Dual `PC817` / `EL817` optocouplers (`OK1`, `OK2`) isolate transceiver `KEY` (`J2` Tip) and `PTT` (`J2` Ring) from USB ground.
  - `1N5819` Schottky diodes (`D1`, `D2`) provide 5V backfeed protection and rig-key reverse-polarity/flyback clamping.
  - Four Fair-Rite Mix 43 axial ferrite beads (`FB1–FB4`) plus `100 nF` RF bypass capacitors (`C1`, `C2`) and external `10 kΩ` pull-ups (`R3`, `R4`) keep nearby QRP antenna RF out of the paddle and rig lines.
  - A `10:1` resistive attenuator (`R6` `10 kΩ` series, `R7` `1 kΩ` shunt) and `1.0 µF` non-polarized DC-blocking capacitor (`C4`) feed transceiver speaker audio cleanly into the `CM108` MIC input without clipping or bias backfeed.
- **Simultaneous TinyUSB CDC Serial + HID Keyboard:**
  - **KiloCW Native Serial Protocol:** Responds to `\x01ID?\n` with `KILOCW_KEYER_V1:HB1B`; handles sub-millisecond `0x01` (Key Down) / `0x02` (Key Up) binary keying, ASCII text TX, and a **10-second stuck-key hardware safety watchdog**.
  - **USB HID Keyboard Mode (VBand / Vail / MorseChat):** Maps Dit/Straight and Dah paddle events to `[` / `]` or `LEFT_CTRL` / `RIGHT_CTRL` (configurable via serial) without blocking rig keying.
  - **Standalone Hardware Keyer Engine:** Physical `SW1` toggle selects Straight Key vs. Iambic Mode A/B; drives `OK1` (`KEY`), `OK2` (`PTT` with configurable hang time), and an adjustable `650 Hz` LEDC PWM piezo sidetone (`LS1`) gated by `SW2`.

---

## ESP32-S3 GPIO Pinout Map (Rev 1.0 — No Strapping Pins Used)

| GPIO | Signal | Direction | Connection |
| :--- | :--- | :--- | :--- |
| `GPIO4` | `PIN_MODE_SW` | Input (`INPUT_PULLUP`) | `SW1` SPDT Toggle (`LOW` = Straight Key, `HIGH` = Iambic Mode A/B) |
| `GPIO5` | `PIN_MUTE_SW` | Input (`INPUT_PULLUP`) | `SW2` SPST Toggle (`LOW` = Sidetone Active, `HIGH` = Muted) |
| `GPIO6` | `PIN_KEY_DIT` | Input (`INPUT_PULLUP`) | `J1` Tip via `FB1`, external `10 kΩ` pull-up (`R3`), `100 nF` (`C1`) to GND |
| `GPIO7` | `PIN_KEY_DAH` | Input (`INPUT_PULLUP`) | `J1` Ring via `FB2`, external `10 kΩ` pull-up (`R4`), `100 nF` (`C2`) to GND |
| `GPIO10` | `PIN_RIG_KEY` | Output | `220 Ω` (`R1`) -> `OK1` Anode -> Isolated `J2` Tip |
| `GPIO11` | `PIN_RIG_PTT` | Output | `220 Ω` (`R2`) -> `OK2` Anode -> Isolated `J2` Ring |
| `GPIO14` | `PIN_SIDETONE` | Output (LEDC PWM) | `1 kΩ` trim pot (`R5`) -> `LS1` 5V Passive Piezo |
| `GPIO15` | `PIN_STATUS_LED` | Output | Front-panel TX/Status LED (`LED1`) |
| `GPIO19/20` | `USB_D-` / `USB_D+` | Bidir | Native TinyUSB OTG to internal Hub (`U3`) |

---

## Bill of Materials Summary

Full line-item parts, specs, vendors, and pricing are maintained in [`BOM.csv`](BOM.csv).

| Category | Key Components | Est. Cost (USD) |
| :--- | :--- | ---: |
| Active Electronics | `U1` ESP32-S3-DevKitC-1, `U2` CM108 PCB, `U3` FE1.1s USB-C Hub, `OK1–OK2` PC817 | \$22.69 |
| Connectors & UI | `J1–J3` 3.5 mm TRS Jacks, `SW1–SW2` Toggles, `LS1` Piezo, `LED1` | \$7.45 |
| RF & Passives | `D1–D2` 1N5819, `R1–R7`, `C1–C4`, `FB1–FB4` Fair-Rite Mix 43 | \$4.45 |
| Board & Cables | `PCB1` Carrier/Protoboard, `CBL1` USB-C + 3.5 mm TRS Cable Kit | \$9.87 |
| **Estimated Subtotal** | **Rev 1.0 Complete Build (excl. shipping & 3D-printed shell)** | **\$44.46** |

---

## Firmware Modes & Serial Control Reference

All serial control commands run over the ESP32-S3 native USB CDC port (`115200 8N1`).

### Hardware Switches
- **`SW1` (`GPIO4`, Mode Toggle):** `LOW` = Straight Key, `HIGH` = Iambic Mode A/B (default Mode B; selectable via serial).
- **`SW2` (`GPIO5`, Sidetone Mute):** `LOW` = Piezo Sidetone Active (`650 Hz` default), `HIGH` = Muted.

### Binary Keying & Safety Watchdog (KiloCW Low-Latency Path)
- `0x01` — **Key Down** (asserts `OK2` PTT + `OK1` KEY immediately with sub-millisecond latency).
- `0x02` — **Key Up** (releases `OK1` KEY; holds `OK2` PTT for the configured hang time).
- `0x18` (`CAN`) / `0x1B` (`ESC`) — **Instant Abort** (releases KEY, PTT, HID keys, and clears any buffered state).
- **10-Second Stuck-Key Watchdog:** If `OK1` (`PIN_RIG_KEY`) remains keyed continuously for more than `10,000 ms`, the firmware automatically forces key-up and drops PTT until inputs return to idle.

### Text Control Commands (Newline-Terminated)
| Command | Response / Effect |
| :--- | :--- |
| `ID?` or `\x01ID?` | Replies `KILOCW_KEYER_V1:HB1B` |
| `PING` or `\x01PING` | Replies `PONG` |
| `STATUS?` | Prints current WPM, Iambic mode, HID mapping, PTT hang ms, and sidetone Hz |
| `WPM:<5-60>` | Sets standalone keyer speed (default `18` WPM) and saves to NVS |
| `IAMBIC:<A\|B>` | Selects Iambic Mode A or Mode B when `SW1` is `HIGH` |
| `HID:<BRACKET\|CTRL\|OFF>` | Maps Dit/Dah paddles to `[` / `]` (default), `LEFT_CTRL` / `RIGHT_CTRL`, or disables HID |
| `PTT_HANG:<0-2000>` | Sets PTT hang time in milliseconds after key-up (default `250 ms`) |
| `TONE:<300-1200>` | Sets LEDC PWM sidetone frequency in Hz (default `650 Hz`) |
| `SWAP:<0\|1>` | Swaps Dit and Dah paddle inputs (`0` = Normal, `1` = Reversed) |

---

## Building & Flashing Firmware

Use the cross-platform flasher script in [`scripts/flash-keyer.sh`](scripts/flash-keyer.sh) (supports macOS and Ubuntu Linux, with zero `llvm`/`clang` dependencies):

```bash
# Build and flash via PlatformIO (auto-detects /dev/cu.usbmodem* or /dev/ttyACM*)
./scripts/flash-keyer.sh --pio

# Flash a pre-built binary via esptool.py
./scripts/flash-keyer.sh --esptool firmware/.pio/build/esp32-s3-devkitc-1/firmware.bin

# Specify a port manually and open the serial monitor after flashing
./scripts/flash-keyer.sh --pio --port /dev/cu.usbmodem1101 --monitor
```

You can also open [`firmware/`](firmware/) directly in PlatformIO (`pio run -d firmware -t upload`) or compile [`firmware/kilocw_keyer.ino`](firmware/kilocw_keyer.ino) in Arduino IDE with **USB Mode: USB-OTG (TinyUSB)** and **USB CDC On Boot: Enabled**.

---

## Building Documentation (`doxygen`)

All firmware headers, sources, and `.ino` shims carry full Doxygen docstrings and `@defgroup` sections. To generate local HTML API documentation:

```bash
doxygen Doxyfile
open docs/doxygen/html/index.html   # macOS (use xdg-open on Linux)
```

Generated HTML is written to `docs/doxygen/` (ignored by git).

---

## Hardware Bring-Up & KiCad Notes

See [`hardware/README.md`](hardware/README.md) for the Rev 1.0 KiCad 8/9 netlist table, 3D-printed enclosure panel cutout dimensions, and the step-by-step bench bring-up & smoke-test checklist.

---

## License

SPDX-License-Identifier: `GPL-3.0-or-later` — Copyright © 2026 John Durham (KD8UFZ).
