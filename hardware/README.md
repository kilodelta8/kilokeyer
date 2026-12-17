# KiloKeyer Rev 1.0 — THT Carrier PCB, KiCad Footprints & Bring-Up Guide

> **⚠️ UNDER DEVELOPMENT — USE / INSTALL AT YOUR OWN RISK**
> This software is actively under development. Features may be incomplete, unstable, or subject to breaking changes. Use, build, or install at your own risk.

> **🔄 CHECK BACK SOON AND OFTEN**
> Updates, fixes, and new features are regularly being pushed to new versions and Git release tags. Check back frequently for the latest releases.

> **🧪 LOOKING FOR TESTERS**
> We are actively looking for community testers to help break, verify, and improve the Ordnance Ecosystem. If you'd like to contribute test reports, explore the projects here:
> - **OrdnanceOS:** [https://kilodelta8.github.io/OrdnanceOS/](https://kilodelta8.github.io/OrdnanceOS/) (Source: [github.com/kilodelta8/OrdnanceOS](https://github.com/kilodelta8/OrdnanceOS))
> - **KiloCW:** [https://kilodelta8.github.io/KiloCW/](https://kilodelta8.github.io/KiloCW/) (Source: [github.com/kilodelta8/KiloCW](https://github.com/kilodelta8/KiloCW))

**Author:** John Durham (KD8UFZ)  
**Revision:** Rev 1.0 (100% Through-Hole + Header-Mounted Carrier PCB)  
**Wiring Reference:** [`../assets/build-diagram.jpeg`](../assets/build-diagram.jpeg)

This directory documents the **Rev 1.0 100% Through-Hole (THT) + Header-Mounted Carrier PCB** design for **KiloKeyer**, including board/enclosure dimensions, KiCad 8/9 footprint & drill tables, critical layout rules, canonical netlist mappings, and the bench bring-up checklist.

---

## 1. Board & Enclosure Mechanical Dimensions

| Parameter | Metric | Imperial | Notes |
| :--- | :--- | :--- | :--- |
| **Carrier PCB Outline (`PCB1`)** | `85.0 mm × 55.0 mm` | `3.35" × 2.17"` | 2-layer FR-4, 1.6 mm thickness, 1 oz copper |
| **Corner Mounting Holes (`HW1`)** | 4× `Ø 3.2 mm` (M3) | `Ø 0.126"` | Inset `4.0 mm` from each corner; M3 × 6 mm nylon/brass standoffs |
| **Internal Vertical Stack Clearance** | `22.0 mm – 25.0 mm` | `0.87" – 0.98"` | Required inside 3D-printed enclosure for `H1/H2` female sockets + `U1` ESP32-S3 |
| **3.5 mm TRS Jacks (`J1–J3`)** | PCB-edge flush | — | `PJ-307` / `SJ1-3523N` horizontal THT; align jack faces flush with enclosure rear wall |
| **Upstream USB-C Hub Cutout (`U3`)** | `9.5 mm × 3.8 mm` | `0.37" × 0.15"` | Rounded slot (`R = 1.6 mm`); add `13.0 mm × 7.5 mm` outer recess if wall > 1.8 mm |
| **Mode Button (`SW1`) / LED (`LED1`)** | `Ø 4.0 mm` actuator / `Ø 3.2 mm` LED | — | Align light-pipe/actuator directly over `SW_PUSH_6mm` and `LED_D3.0mm` |

---

## 2. Critical PCB Layout Warnings (Read Before Routing!)

> [!WARNING]
> **Caliper-Check `U1` (`ESP32-S3-DevKitC-1`) Row Spacing Before Ordering PCBs:**  
> Genuine Espressif `ESP32-S3-DevKitC-1` boards use **`25.4 mm` (`1.00"` / 10× 2.54 mm grid)** spacing between `H1` and `H2`. Some third-party ESP32-S3 clones use **`22.86 mm` (`0.90"` / 9× 2.54 mm grid)**. Measure your physical board pin-row-to-pin-row with calipers before locking `H1`/`H2` placement in KiCad!

1. **Direct Header USB OTG Routing (No Internal USB Cable):**  
   `U1` plugs into `H1`/`H2` (`1×22-pin` female sockets), routing `GPIO19` (`USB_D-`) and `GPIO20` (`USB_D+`) directly on the PCB to Hub Port 1 (`H5`). Route `D+` and `D-` as **short, parallel, length-matched traces** (`< 30 mm` total) from `H5` → `U1` and `H6` → `H3` (`U2` CM108) with uninterrupted `GND_USB` return copper beneath them.
2. **Copper-Free Galvanic Isolation Moat (`OK1`, `OK2`, `J2`):**  
   Maintain a continuous **≥ 3.0 mm copper-free keepout moat** on both Top and Bottom copper layers running directly underneath `OK1` (`SKT1`) and `OK2` (`SKT2`). Keep `GND_USB` pours strictly on the MCU/hub side and `GND_RIG` (`OK1/OK2` Emitters, `D2` Anode, `J2` Sleeve) strictly on the transceiver side—**never bridge the two grounds**.
3. **RF Bypass Placement (`FB1–FB4`, `C1–C2`):**  
   Place `FB1`/`FB2` and `C1`/`C2` (`100 nF` ceramic disc) immediately adjacent to `J1` (Paddle In) with short ground legs into the `GND_USB` plane. Place `FB3`/`FB4` and `D2` immediately adjacent to `J2` (Rig Out) inside the isolated `GND_RIG` zone.

---

## 3. KiCad 8/9 Footprint & Drill Size Lookup Table

All parts in [`../BOM.csv`](../BOM.csv) use standard KiCad 8/9 THT library footprints:

| RefDes | Part / Value | KiCad 8/9 Footprint | Nominal Hole / Drill |
| :--- | :--- | :--- | :--- |
| `H1–H2` | 2× 1×22-pin Female Header (`U1` socket) | `Connector_PinSocket_2.54mm:PinSocket_1x22_P2.54mm_Vertical` | `1.00 mm` |
| `H3–H4` | 2× 1×4-pin M/F Header Pair (`U2` CM108) | `Connector_PinSocket_2.54mm:PinSocket_1x04_P2.54mm_Vertical` | `1.00 mm` |
| `H5–H6` | 2× 1×4-pin Male Header (`U3` Hub Ports 1–2) | `Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical` | `1.00 mm` |
| `OK1–OK2` / `SKT1–SKT2` | PC817 DIP-4 + Optional 4-Pin DIP Sockets | `Package_DIP:DIP-4_W7.62mm` | `0.80 mm` |
| `J1–J3` | 3.5 mm PCB-Mount Stereo TRS (`PJ-307` / `SJ1-3523N`) | `Connector_Audio:Jack_3.5mm_PJ307_Horizontal` | `1.20 mm` – `1.60 mm` |
| `SW1` | 6×6 mm THT Momentary Pushbutton (Mode Cycle) | `Button_Switch_THT:SW_PUSH_6mm` | `1.00 mm` |
| `SW2` | THT Miniature SPST Toggle/Slide (Sidetone Mute) | `Button_Switch_THT:SW_Slide_1P2T_CK_OS102011MS2QN1` | `1.00 mm` |
| `LS1` | 5V Passive Piezo 12 mm (7.62 mm pitch) | `Buzzer_Beeper:Buzzer_12x9.5RM7.6` | `0.90 mm` |
| `R5` | Bourns `3362P-1-102LF` 1 kΩ Trimmer | `Potentiometer_THT:Potentiometer_Bourns_3362P_Vertical` | `0.90 mm` |
| `LED1` | 3 mm / 5 mm THT Status/TX LED | `LED_THT:LED_D3.0mm` | `0.90 mm` |
| `R1–R4`, `R6–R8` | 1/4W 1% Axial Metal Film Resistors | `Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P10.16mm_Horizontal` | `0.80 mm` |
| `D1–D2` | 1N5819 Schottky Diode (DO-41 Axial) | `Diode_THT:D_DO-41_SOD81_P10.16mm_Horizontal` | `1.00 mm` |
| `C1–C2` | 100 nF 50V Ceramic Disc (`5.0 mm` pitch) | `Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm` | `0.80 mm` |
| `C3` | 10 µF 25V Radial Electrolytic | `Capacitor_THT:CP_Radial_D5.0mm_P2.00mm` | `0.80 mm` |
| `C4` | 1.0 µF 50V Non-Polarized Film Cap | `Capacitor_THT:C_Rect_L7.2mm_W3.5mm_P5.00mm_FKS2_FKP2_MKS2_MKP2` | `0.80 mm` |
| `FB1–FB4` | Fair-Rite Mix 43 Axial Ferrite Bead (`2743001112`) | `Inductor_THT:L_Axial_L9.5mm_D4.0mm_P12.70mm_Horizontal_Fastron_SMCC` | `0.90 mm` |
| `HW1` | 4× M3 Corner Mounting Holes | `MountingHole:MountingHole_3.2mm_M3` | `3.20 mm` (NPTH) |

---

## 4. Canonical KiCad Netlist & Header Pin Assignments

### Power & Internal USB 2.0 Hub (`U3` → `H5`/`H6` → `U1`/`U2`)
| Net Name | Source Pin | Destination Pin(s) | Notes |
| :--- | :--- | :--- | :--- |
| `VBUS_5V` | `H5` Pin 1 / `H6` Pin 1 (from `U3` 5V) | `D1` (1N5819) Anode → `H1` (`U1` 5V), `H3` Pin 1 (`U2` 5V), `C3` (+) 10 µF | `D1` blocks 5V backfeed if `U1` is plugged in directly during bench flashing |
| `GND_USB` | `H5` Pin 2 / `H6` Pin 2 (`U3` GND) | `H1/H2` (`U1` GND), `H3` Pin 2 & `H4` Pin 4 (`U2` GND/AGND), `C1–C3` (-), `OK1/OK2` Pin 2, `J1` Sleeve, `SW1` Com, `SW2` Com, `LS1` (-), `LED1` Cathode | Common digital/USB ground domain |
| `3V3` | `H1` (`U1` 3V3 Out) | `R3` (10 kΩ) Top, `R4` (10 kΩ) Top | External paddle pull-up rail for HF RF immunity |
| `USB_P1_DM` | `H5` Pin 3 (`U3` Port 1 D-) | `H2` (`U1` `GPIO19` `USB_D-`) | Route short & parallel with `USB_P1_DP` |
| `USB_P1_DP` | `H5` Pin 4 (`U3` Port 1 D+) | `H2` (`U1` `GPIO20` `USB_D+`) | Route short & parallel with `USB_P1_DM` |
| `USB_P2_DM` | `H6` Pin 3 (`U3` Port 2 D-) | `H3` Pin 3 (`U2` CM108 D-) | Route short & parallel with `USB_P2_DP` |
| `USB_P2_DP` | `H6` Pin 4 (`U3` Port 2 D+) | `H3` Pin 4 (`U2` CM108 D+) | Route short & parallel with `USB_P2_DM` |

### Controls, Paddle Inputs & Isolated Rig Keying (`SW1–SW2`, `J1–J3`, `OK1–OK2`)
| Net Name | Source Pin | Destination Pin(s) | Notes |
| :--- | :--- | :--- | :--- |
| `MODE_BTN` | `U1` `GPIO4` (`PIN_MODE_BTN`) | `SW1` (6×6 mm Momentary) → `GND_USB` | `INPUT_PULLUP`; short press cycles Straight → Iambic A → Iambic B |
| `MUTE_SW` | `U1` `GPIO5` (`PIN_MUTE_SW`) | `SW2` (SPST Toggle/Slide) → `GND_USB` | `INPUT_PULLUP`; `LOW` = Sidetone Active, `HIGH` = Muted |
| `KEY_DIT` | `U1` `GPIO6` (`PIN_KEY_DIT`) | `R3` (10 kΩ to `3V3`), `C1` (100 nF to `GND_USB`), `FB1` → `J1` Tip | Place `FB1` & `C1` right at `J1` |
| `KEY_DAH` | `U1` `GPIO7` (`PIN_KEY_DAH`) | `R4` (10 kΩ to `3V3`), `C2` (100 nF to `GND_USB`), `FB2` → `J1` Ring | Place `FB2` & `C2` right at `J1` |
| `RIG_KEY_DRV` | `U1` `GPIO10` (`PIN_RIG_KEY`) | `R1` (220 Ω) → `OK1` Pin 1 (Anode) | `OK1` Pin 2 (Cathode) → `GND_USB` (~9.5 mA LED drive) |
| `RIG_PTT_DRV` | `U1` `GPIO11` (`PIN_RIG_PTT`) | `R2` (220 Ω) → `OK2` Pin 1 (Anode) | `OK2` Pin 2 (Cathode) → `GND_USB` (~9.5 mA LED drive) |
| `ISO_RIG_KEY` | `OK1` Pin 4 (Collector) | `D2` (1N5819) Cathode, `FB3` → `J2` Tip | `D2` Anode → `GND_RIG` (polarity/flyback clamp) |
| `ISO_RIG_PTT` | `OK2` Pin 4 (Collector) | `FB4` → `J2` Ring | Isolated transceiver PTT output |
| `GND_RIG` | `OK1` Pin 3, `OK2` Pin 3 (Emitters) | `D2` Anode, `J2` Sleeve | **Isolated across copper-free moat from `GND_USB`** |
| `SIDETONE_PWM` | `U1` `GPIO14` (`PIN_SIDETONE`) | `R5` (1 kΩ Bourns Trimmer) → `LS1` (+) | `LS1` (-) → `GND_USB`; 650 Hz LEDC PWM |
| `STATUS_LED` | `U1` `GPIO15` (`PIN_STATUS_LED`) | `R8` (1 kΩ Axial) → `LED1` Anode | `LED1` Cathode → `GND_USB`; mirrors TX & 1×/2×/3× mode blinks |
| `RIG_SPK_IN` | `J3` Tip (Rig Speaker Audio) | `R6` (10 kΩ) → `R7` (1 kΩ to `GND_USB`) → `C4` (1.0 µF NP) → `H4` Pin 1 (`U2` `MIC_IN`) | 10:1 attenuator (-20.8 dB) + DC-blocking pad |

---

## 5. Bench Bring-Up & Smoke-Test Checklist

Perform every step **before** plugging a transceiver into `J2` or `J3`.

1. **Unpowered Isolation Check:** Measure resistance between `J2` Sleeve (`GND_RIG`) and USB-C shell (`GND_USB`). **Expected:** Open circuit (`OL` / `> 10 MΩ`).
2. **Power Rail Check:** Plug `U3` upstream USB-C into a 5V power meter. Verify idle draw `< 120 mA`, `VBUS_5V` after `D1` = `4.6–5.0 V`, `U1` `3V3` = `3.25–3.35 V`, and `GPIO6`/`GPIO7` idle = `~3.3 V`.
3. **USB Composite Enumeration:** Confirm host sees both `KiloKeyer Rev1` (`USBCDC` + `USBHIDKeyboard`) and `CM108` 16-bit/48 kHz audio. Send `ID?\n` at `115200 8N1` → expect `KILOCW_KEYER_V1:HB1B`.
4. **3-Mode Momentary Button Test (`SW1`):** Press `SW1` (`GPIO4`) repeatedly. Confirm `LED1` blinks **1× / 2× / 3×**, `LS1` sounds Morse **`S` / `A` / `B`** (when `SW2` is `LOW`), `STATUS?` updates `MODE=STRAIGHT|IAMBIC_A|IAMBIC_B`, and the selected mode persists across a power cycle.
5. **Optocoupler & 10s Watchdog Test:** Put multimeter in diode/continuity mode across `J2` Tip/Sleeve (`OK1`) and Ring/Sleeve (`OK2`). Key `J1` or send `0x01` → verify conduction (`~0.1–0.3 V`) and `250 ms` PTT hang tail. Hold key-down for 10 seconds → confirm `ERR:WATCHDOG_KEY_UP` and immediate open-circuit release.
6. **10:1 CM108 Audio Pad Check:** Inject a `1 kHz` `1.5–2.0 Vpp` tone into `J3` Tip/Sleeve; confirm `~135–180 mVpp` across `R7`, `0.00 V DC` on `J3` Tip (`C4` blocking electret bias), and clean `-12` to `-6 dBFS` input in KiloCW.
