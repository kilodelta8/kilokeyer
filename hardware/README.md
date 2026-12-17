# KiloKeyer Rev 1.0 — Hardware, KiCad Netlist & Bench Bring-Up Guide

**Author:** John Durham (KD8UFZ)  
**Revision:** Rev 1.0 (ESP32-S3-DevKitC-1 + CM108 + FE1.1s Composite USB-C Hub)  
**Wiring Reference:** [`../assets/build-diagram.jpeg`](../assets/build-diagram.jpeg)

This directory holds hardware schematic notes, KiCad 8/9 netlist mappings, enclosure panel-cutout dimensions, and the bench bring-up / smoke-test procedure for **KiloKeyer Rev 1.0**.

---

## 1. KiCad 8/9 Canonical Netlist & Connection Table

Use this table as the single source of truth when capturing the Rev 1.0 schematic in KiCad 8/9. Keep **USB Ground (`GND_USB`)** strictly isolated from **Rig Ground (`GND_RIG`)** across the `OK1`/`OK2` optocoupler barrier.

### Power & Internal USB 2.0 Hub (`U3` FE1.1s)
| Net Name | Source Pin | Destination Pin(s) | Notes |
| :--- | :--- | :--- | :--- |
| `VBUS_5V` | `U3` Upstream USB-C VBUS | `D1` (1N5819) Anode -> `U1` 5V, `U2` 5V, `C3` (+) 10 µF | `D1` prevents backfeeding 5V if `U1` is plugged in directly during flashing |
| `GND_USB` | `U3` Upstream USB-C GND | `U1` GND, `U2` GND, `C1`–`C3` (-), `OK1` Pin 2, `OK2` Pin 2, `J1` Sleeve, `SW1` Com, `SW2` Com, `LS1` (-), `LED1` Cathode | Common digital/USB ground domain |
| `3V3` | `U1` 3V3 Regulator Out | `R3` (10 kΩ) Top, `R4` (10 kΩ) Top | External paddle pull-up rail for strong HF RF immunity |
| `USB_P1_DM` | `U3` Port 1 D- | `U1` `GPIO19` (`USB_D-`) | Route as short twisted pair / 90 Ω differential pair |
| `USB_P1_DP` | `U3` Port 1 D+ | `U1` `GPIO20` (`USB_D+`) | Route as short twisted pair / 90 Ω differential pair |
| `USB_P2_DM` | `U3` Port 2 D- | `U2` CM108 D- | Internal 16-bit/48 kHz UAC audio codec |
| `USB_P2_DP` | `U3` Port 2 D+ | `U2` CM108 D+ | Internal 16-bit/48 kHz UAC audio codec |

### Control Switches, Paddle Inputs & RF Filtering (`J1`, `SW1`, `SW2`)
| Net Name | Source Pin | Destination Pin(s) | Notes |
| :--- | :--- | :--- | :--- |
| `MODE_SW` | `U1` `GPIO4` (`PIN_MODE_SW`) | `SW1` (SPDT Toggle) Throw -> `GND_USB` | `INPUT_PULLUP`; `LOW` = Straight Key, `HIGH` = Iambic Mode A/B |
| `MUTE_SW` | `U1` `GPIO5` (`PIN_MUTE_SW`) | `SW2` (SPST Toggle) Throw -> `GND_USB` | `INPUT_PULLUP`; `LOW` = Sidetone Active, `HIGH` = Muted |
| `KEY_DIT` | `U1` `GPIO6` (`PIN_KEY_DIT`) | `R3` (10 kΩ to `3V3`), `C1` (100 nF to `GND_USB`), `FB1` (Mix 43) -> `J1` Tip | Place `C1` and `FB1` immediately adjacent to `J1` |
| `KEY_DAH` | `U1` `GPIO7` (`PIN_KEY_DAH`) | `R4` (10 kΩ to `3V3`), `C2` (100 nF to `GND_USB`), `FB2` (Mix 43) -> `J1` Ring | Place `C2` and `FB2` immediately adjacent to `J1` |

### Isolated Rig Keying & PTT Outputs (`OK1`, `OK2`, `J2`)
| Net Name | Source Pin | Destination Pin(s) | Notes |
| :--- | :--- | :--- | :--- |
| `RIG_KEY_DRV` | `U1` `GPIO10` (`PIN_RIG_KEY`) | `R1` (220 Ω) -> `OK1` (PC817) Pin 1 (Anode) | `OK1` Pin 2 (Cathode) -> `GND_USB` (~10 mA LED drive) |
| `RIG_PTT_DRV` | `U1` `GPIO11` (`PIN_RIG_PTT`) | `R2` (220 Ω) -> `OK2` (PC817) Pin 1 (Anode) | `OK2` Pin 2 (Cathode) -> `GND_USB` (~10 mA LED drive) |
| `ISO_RIG_KEY` | `OK1` Pin 4 (Collector) | `D2` (1N5819) Cathode, `FB3` (Mix 43) -> `J2` Tip | `D2` Anode -> `GND_RIG` (reverse polarity / inductive flyback clamp) |
| `ISO_RIG_PTT` | `OK2` Pin 4 (Collector) | `FB4` (Mix 43) -> `J2` Ring | Isolated transceiver PTT line |
| `GND_RIG` | `OK1` Pin 3 (Emitter), `OK2` Pin 3 (Emitter) | `D2` Anode, `J2` Sleeve | **Galvanically isolated from `GND_USB` (do NOT bridge!)** |

### Local Sidetone, Status LED & RX Audio Pad (`LS1`, `LED1`, `J3`, `U2`)
| Net Name | Source Pin | Destination Pin(s) | Notes |
| :--- | :--- | :--- | :--- |
| `SIDETONE_PWM` | `U1` `GPIO14` (`PIN_SIDETONE`) | `R5` (1 kΩ Trim Pot) -> `LS1` (+) Passive Piezo | `LS1` (-) -> `GND_USB`; driven by 650 Hz LEDC PWM |
| `STATUS_LED` | `U1` `GPIO15` (`PIN_STATUS_LED`) | 330 Ω series resistor -> `LED1` Anode | `LED1` Cathode -> `GND_USB`; mirrors TX/key-down |
| `RIG_SPK_IN` | `J3` Tip (Rig Speaker Audio) | `R6` (10 kΩ) Series -> `AUDIO_PAD_NODE` | Connects to transceiver headphone/speaker output |
| `AUDIO_PAD_NODE` | `R6` Output | `R7` (1 kΩ) Shunt to `GND_USB`, `C4` (1.0 µF NP) -> `U2` CM108 MIC In | 10:1 attenuator (-20.8 dB); `C4` blocks CM108 electret bias |
| `RIG_AUD_GND` | `J3` Sleeve | `U2` CM108 AGND (`GND_USB`) | Keep audio return short directly to `U2` AGND pad |

---

## 2. Mechanical Panel-Cutout Dimensions (3D-Printed Enclosure)

Target wall thickness: **2.0 mm – 2.5 mm** (PETG or ASA recommended for portable/field temperature stability). Include **+0.2 mm** radial tolerance for FDM printers.

| Panel Feature | RefDes | Cutout Shape & Nominal Dimension | Clearance / Mounting Notes |
| :--- | :--- | :--- | :--- |
| Paddle In Jack (3.5 mm TRS) | `J1` | Circular Ø **6.2 mm** (6 mm bushing) or Ø **8.2 mm** (8 mm panel bushing) | Min 14 mm center-to-center spacing between adjacent TRS jacks |
| Rig Out Jack (3.5 mm TRS) | `J2` | Circular Ø **6.2 mm** (6 mm bushing) or Ø **8.2 mm** (8 mm panel bushing) | Label clearly: `RIG KEY/PTT (ISO)` |
| Rig Audio Jack (3.5 mm TRS) | `J3` | Circular Ø **6.2 mm** (6 mm bushing) or Ø **8.2 mm** (8 mm panel bushing) | Label clearly: `RIG AUDIO` |
| Mode Toggle (Straight / Iambic) | `SW1` | Circular Ø **6.3 mm** (1/4" miniature toggle bushing) | Add 1.5 mm anti-rotation keyway notch if using locking washer |
| Sidetone Mute Toggle | `SW2` | Circular Ø **6.3 mm** (1/4" miniature toggle bushing) | Space >= 14 mm from `SW1` for gloved finger access |
| Front-Panel Status LED | `LED1` | Circular Ø **3.2 mm** (direct press-fit) or Ø **4.5 mm** (3 mm LED bezel) | Recessed or flush mount |
| Upstream USB-C Hub Port | `U3` | Rounded slot **9.5 mm × 3.8 mm** (R = 1.6 mm corners) | Add **13.0 mm × 7.5 mm** outer recess if panel wall > 1.8 mm so USB-C plug boots seat fully |
| Piezo Acoustic Vent | `LS1` | 5× Ø **2.0 mm** holes in a 10 mm circle | Align centered over `LS1` 12 mm piezo element |

---

## 3. Bench Bring-Up & Smoke-Test Checklist

Perform every step **before** connecting a transceiver to `J2` or `J3`.

### Step 1: Unpowered Visual & Isolation Check
- [ ] Inspect all solder joints on `U1`, `U2`, `U3`, `OK1`, `OK2`, `D1`, and `D2` for bridges and correct polarity (pin 1 dot on `OK1`/`OK2`; cathode band on `D1`/`D2`).
- [ ] Set a digital multimeter to **Continuity / Resistance (20 MΩ)** and measure between `J2` Sleeve (`GND_RIG`) and the USB-C shell (`GND_USB`). **Expected:** Open circuit (`OL` / `> 10 MΩ`). Do not proceed if continuity exists!

### Step 2: Power Rail Verification (No Rig Connected)
- [ ] Connect the upstream USB-C cable (`U3`) to a current-limited 5V USB power meter or powered hub.
- [ ] Verify idle current draw is **< 120 mA** and no IC (`U1`, `U2`, `U3`) gets warm.
- [ ] Measure `VBUS_5V` after `D1` (1N5819): **Expected:** `4.6 V – 5.0 V`.
- [ ] Measure `U1` `3V3` pin relative to `GND_USB`: **Expected:** `3.25 V – 3.35 V`.
- [ ] Measure `GPIO6` (Dit) and `GPIO7` (Dah) idle voltage: **Expected:** `~3.3 V` (held high by `R3`/`R4`). Grounding `J1` Tip/Ring drops the corresponding pin to `< 0.1 V`.

### Step 3: USB Composite Enumeration & Serial Protocol
- [ ] Confirm the host OS enumerates **both** devices behind the `FE1.1s` hub:
  1. `KiloKeyer Rev1` (`USBCDC` serial port + `USBHIDKeyboard` interface)
  2. `CM108` USB Audio Device (16-bit / 48 kHz input & output)
- [ ] Open the USB CDC port at `115200 8N1` and send `ID?\n`. **Expected reply:** `KILOCW_KEYER_V1:HB1B`.
- [ ] Toggle `SW1` (`GPIO4`) and `SW2` (`GPIO5`) and send `STATUS?\n` to confirm both toggles report correctly.

### Step 4: Optocoupler Keying & Safety Watchdog Test
- [ ] Set a multimeter to **Diode / Continuity Mode**: red probe on `J2` Tip (`ISO_RIG_KEY`), black probe on `J2` Sleeve (`GND_RIG`).
- [ ] Key `J1` (or send `0x01` over serial): confirm `LED1` lights, sidetone sounds when `SW2` is `LOW` (unmuted), and multimeter drops from `OL` to conducting (`~0.1 V – 0.3 V` CE saturation).
- [ ] Repeat on `J2` Ring (`ISO_RIG_PTT`) to `J2` Sleeve (`GND_RIG`) and verify `OK2` holds for the `250 ms` PTT hang tail after key-up.
- [ ] Hold key-down continuously for **10 seconds**: confirm the firmware triggers the safety watchdog, prints `ERR:WATCHDOG_KEY_UP`, and forces both `OK1` and `OK2` back to open-circuit (`OL`).

### Step 5: 10:1 CM108 Audio Pad Level Check
- [ ] Feed a `1 kHz` sine wave (or transceiver speaker output at normal listening volume, `~1.5 Vpp – 2.0 Vpp`) into `J3` Tip/Sleeve.
- [ ] Measure AC voltage across `R7` (`1 kΩ` shunt) before `C4`: **Expected:** `~1/11` of input (`~135 mVpp – 180 mVpp`, `-20.8 dB`).
- [ ] Measure DC voltage on `J3` Tip with `U2` powered: **Expected:** `0.00 V DC` (confirms `C4` is blocking the CM108 electret mic bias from reaching the rig speaker output).
- [ ] Open KiloCW or an OS audio recorder, select the `CM108` input, and verify clean, unclipped CW audio peaking around `-12 dBFS` to `-6 dBFS`.
