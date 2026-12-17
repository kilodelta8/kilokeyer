/**
 * @file    config.h
 * @author  John Durham (KD8UFZ)
 * @brief   Rev 1.0 THT carrier PCB pinout, 3-mode enum, timing constants, and USB IDs.
 * @details Single source of truth for the ESP32-S3-DevKitC-1 Rev 1.0 100% Through-Hole
 *          (THT) + header-mounted carrier PCB (85.0 mm x 55.0 mm). Every GPIO assignment
 *          intentionally avoids ESP32-S3 boot-strapping pins (GPIO0, GPIO3, GPIO45, GPIO46)
 *          so plugged-in paddles, pressed buttons, or optocoupler loads can never trap the
 *          MCU in ROM download mode at power-on.
 *
 *          Hardware signal topology on the Rev 1.0 carrier PCB:
 *          - Upstream USB-C -> FE1.1s 4-port hub (U3) -> H5 (Port 1): U1 ESP32-S3 OTG (GPIO19/20)
 *                                                     -> H6/H3 (Port 2): U2 CM108 16-bit/48kHz Audio
 *          - J1 (Paddle In) -> Mix 43 beads (FB1/FB2) + 10k pull-ups (R3/R4) + 100nF (C1/C2)
 *          - J2 (Rig Out)   -> Socketed PC817 optocouplers (OK1 KEY, OK2 PTT) across isolation moat
 *          - SW1 (GPIO4)    -> 6x6 mm THT momentary pushbutton cycling Straight / Iambic A / Iambic B
 *
 * @note    Do not change PIN_RIG_KEY, PIN_RIG_PTT, or KILOCW_USB_ID_STRING without
 *          updating both the Rev 1.0 schematic (hardware/README.md) and the host-side
 *          driver in kilodelta8/KiloCW.
 * @license SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KILOCW_KEYER_CONFIG_H
#define KILOCW_KEYER_CONFIG_H

#include <stdint.h>

// ============================================================================
/**
 * @defgroup keyer_modes Standalone Keyer Operating Modes
 * @brief    Three-state keyer mode selector cycled by SW1 (GPIO4) and stored in NVS.
 * @{
 */
// ============================================================================

/**
 * @brief   Standalone physical paddle / keyer operating modes.
 * @details Cycled sequentially on every short press of momentary pushbutton SW1
 *          (GPIO4): `MODE_STRAIGHT (1 blink / 'S') -> MODE_IAMBIC_A (2 blinks / 'A')
 *          -> MODE_IAMBIC_B (3 blinks / 'B') -> MODE_STRAIGHT`. Persisted in ESP32-S3
 *          NVS flash so your preferred keying style survives power cycles.
 */
enum KeyerMode : uint8_t {
  MODE_STRAIGHT = 0,  ///< Straight Key / manual bug: J1 Tip or Ring keys directly (1 blink / 'S').
  MODE_IAMBIC_A = 1,  ///< Iambic Mode A: finishes current element only on squeeze release (2 blinks / 'A').
  MODE_IAMBIC_B = 2,  ///< Iambic Mode B: inserts one alternate element after squeeze release (3 blinks / 'B').
};

/** @brief Factory default standalone keyer mode on a freshly erased ESP32-S3 NVS. */
constexpr KeyerMode DEFAULT_KEYER_MODE = MODE_IAMBIC_B;

/** @} */  // end of keyer_modes

// ============================================================================
/**
 * @defgroup hardware_pins Rev 1.0 ESP32-S3 GPIO Pinout
 * @brief    Non-strapping GPIO assignments for the momentary mode button, mute switch,
 *           RF-filtered paddles, socketed optocouplers, piezo sidetone, and status LED.
 * @{
 */
// ============================================================================

/**
 * @brief   Momentary Mode Cycle tactile pushbutton (SW1, 6x6 mm THT) input pin.
 * @details Configured as INPUT_PULLUP (active-LOW to GND_USB). Each debounced short
 *          press cycles Straight -> Iambic Mode A -> Iambic Mode B, saves to NVS,
 *          blinks LED1 (1x/2x/3x), and sounds Morse 'S'/'A'/'B' on LS1 if unmuted.
 */
constexpr int PIN_MODE_BTN   = 4;

/**
 * @brief   SPST Sidetone Mute toggle/slide switch (SW2, THT) input pin.
 * @details Configured as INPUT_PULLUP. Grounding GPIO5 (LOW) enables local piezo
 *          sidetone on LS1; opening the switch (HIGH) mutes LS1 immediately—useful
 *          when your transceiver's built-in sidetone is already in your headphones.
 */
constexpr int PIN_MUTE_SW    = 5;

/**
 * @brief   3.5 mm TRS Paddle Tip input (Dit / Straight Key) on J1.
 * @details Wired through Fair-Rite Mix 43 axial ferrite bead FB1 (2743001112),
 *          stiffened by an external 10 kOhm axial pull-up (R3) to 3.3V and shunted
 *          by a 100 nF ceramic disc RF bypass cap (C1) right at J1. Active-LOW.
 */
constexpr int PIN_KEY_DIT    = 6;

/**
 * @brief   3.5 mm TRS Paddle Ring input (Dah) on J1.
 * @details Mirrors PIN_KEY_DIT's RF-hardened front end: J1 Ring -> FB2 (Mix 43) ->
 *          10 kOhm external pull-up (R4) + 100 nF ceramic disc cap (C2) to GND_USB.
 */
constexpr int PIN_KEY_DAH    = 7;

/**
 * @brief   Isolated Rig KEY output driving socketed optocoupler OK1 (PC817/EL817).
 * @details Pulling GPIO10 HIGH pushes ~9.5 mA through R1 (220 Ohm) into OK1's IR LED,
 *          saturating the isolated phototransistor across the copper-free moat to short
 *          J2 Tip to J2 Sleeve (GND_RIG) without sharing USB ground with the rig.
 */
constexpr int PIN_RIG_KEY    = 10;

/**
 * @brief   Isolated Rig PTT output driving socketed optocoupler OK2 (PC817/EL817).
 * @details Pulling GPIO11 HIGH drives ~9.5 mA through R2 (220 Ohm) into OK2's LED,
 *          closing J2 Ring to J2 Sleeve (GND_RIG). Asserted with KEY and held through
 *          the configurable PTT hang tail so T/R relays don't chatter between elements.
 */
constexpr int PIN_RIG_PTT    = 11;

/**
 * @brief   LEDC PWM sidetone output driving 12 mm passive piezo transducer LS1.
 * @details Routed through Bourns 3362P 1 kOhm trim pot R5 so you can dial in bench
 *          volume cleanly without overloading GPIO14's 3.3V output driver.
 */
constexpr int PIN_SIDETONE   = 14;

/**
 * @brief   Status / Mode / TX indicator LED (LED1, 3 mm/5 mm THT) output pin.
 * @details Active-HIGH through R8 (1 kOhm 1/4W axial resistor, ~1.5 mA crisp glow).
 *          Mirrors live key-down state on OK1 and blinks 1x/2x/3x on SW1 mode change.
 */
constexpr int PIN_STATUS_LED = 15;

// NOTE: GPIO19 (USB_D-) and GPIO20 (USB_D+) route directly through U1's 1x22 female
// headers (H1/H2) across short, parallel traces to Hub Port 1 (H5 -> U3 FE1.1s).
// Never assign any peripheral or GPIO function to GPIO19 or GPIO20.

/** @} */  // end of hardware_pins

// ============================================================================
/**
 * @defgroup timing_constants Keyer Timing, Debounce & Safety Limits
 * @brief    Microsecond/millisecond timing windows, PARIS WPM bounds, feedback
 *           blink/tone timings, LEDC parameters, and the 10-second safety guard.
 * @{
 */
// ============================================================================

/**
 * @brief   Software debounce window for mechanical paddle contacts, in microseconds.
 * @details Combined with the external 10 kOhm / 100 nF RC filter on J1 (tau = 1 ms),
 *          a 5 ms (5000 us) stability window cleanly rejects contact chatter while
 *          staying far below a single dit at 60 WPM (20 ms dit).
 */
constexpr uint32_t DEBOUNCE_US           = 5000UL;

/**
 * @brief   Software debounce window for momentary Mode Button SW1 (GPIO4), in ms.
 * @details 40 ms sits squarely in the 30-50 ms sweet spot for 6x6 mm tactile dome
 *          switches, eliminating double-cycles on a single thumb press.
 */
constexpr uint32_t MODE_BTN_DEBOUNCE_MS  = 40UL;

/**
 * @brief   Software debounce window for SPST Mute Switch SW2 (GPIO5), in ms.
 * @details 20 ms suppresses mechanical toggle/slide contact bounce cleanly.
 */
constexpr uint32_t SWITCH_DEBOUNCE_MS    = 20UL;

/** @brief LED1 on/off half-period in milliseconds for 1x/2x/3x mode blink feedback. */
constexpr uint32_t MODE_LED_BLINK_MS     = 140UL;

/** @brief Dit duration in milliseconds (~18.5 WPM) for audible 'S'/'A'/'B' mode chime. */
constexpr uint32_t MODE_TONE_DIT_MS      = 65UL;

/** @brief Default standalone keyer speed in WPM (PARIS standard: dit = 1200 ms / WPM). */
constexpr uint8_t  DEFAULT_WPM           = 18;
/** @brief Minimum allowed keyer speed in WPM. */
constexpr uint8_t  MIN_WPM               = 5;
/** @brief Maximum allowed keyer speed in WPM (20 ms dit ceiling). */
constexpr uint8_t  MAX_WPM               = 60;

/** @brief Default local piezo sidetone frequency in Hz (comfortable CW center pitch). */
constexpr uint16_t DEFAULT_SIDETONE_HZ   = 650;
/** @brief Minimum configurable sidetone pitch in Hz. */
constexpr uint16_t MIN_SIDETONE_HZ       = 300;
/** @brief Maximum configurable sidetone pitch in Hz. */
constexpr uint16_t MAX_SIDETONE_HZ       = 1200;

/** @brief ESP32-S3 LEDC PWM channel index used on Arduino-ESP32 v2 cores. */
constexpr uint8_t  SIDETONE_LEDC_CHANNEL = 0;
/** @brief LEDC PWM duty resolution in bits (8-bit gives 0..255 duty steps). */
constexpr uint8_t  SIDETONE_LEDC_RES_BIT = 8;
/** @brief 50% square-wave duty cycle (128/256) for maximum passive piezo efficiency. */
constexpr uint32_t SIDETONE_LEDC_DUTY    = 128;

/** @brief Default PTT hang tail in milliseconds after KEY releases (prevents relay chatter). */
constexpr uint16_t DEFAULT_PTT_HANG_MS   = 250;
/** @brief Maximum configurable PTT hang tail in milliseconds (2.0 seconds). */
constexpr uint16_t MAX_PTT_HANG_MS       = 2000;

/**
 * @brief   Hard stuck-key safety watchdog threshold in milliseconds (10 seconds).
 * @warning If OK1 remains continuously keyed for 10,000 ms—due to a crashed host PC,
 *          unplugged USB cable mid-TX, or shorted paddle cable—the firmware forces OK1
 *          and OK2 open to protect QRP transmitter PA finals from overheating.
 */
constexpr uint32_t STUCK_KEY_WATCHDOG_MS = 10000UL;

/** @} */  // end of timing_constants

// ============================================================================
/**
 * @defgroup usb_protocol USB Identity, Opcodes & NVS Storage
 * @brief    TinyUSB descriptor strings, KiloCW binary keying opcodes, and NVS keys.
 * @{
 */
// ============================================================================

/** @brief Canonical handshake response expected by the kilodelta8/KiloCW serial driver. */
constexpr const char* KILOCW_USB_ID_STRING     = "KILOCW_KEYER_V1:HB1B";

/** @brief USB product descriptor string shown in macOS/Linux/Windows device lists. */
constexpr const char* USB_PRODUCT_NAME         = "KiloKeyer Rev1";

/** @brief USB manufacturer descriptor string exposed by TinyUSB. */
constexpr const char* USB_MANUFACTURER_NAME    = "John Durham (KD8UFZ)";

/**
 * @brief   USB bMaxPower descriptor value in milliamps.
 * @details Declaring 90 mA (<100 mA threshold) prevents iOS/iPadOS/Android accessory
 *          power warnings during portable QRP/POTA/SOTA operation.
 */
constexpr uint16_t    USB_MAX_POWER_MA         = 90;

/** @brief Binary host-to-keyer opcode: assert Rig KEY/PTT immediately (sub-ms latency). */
constexpr uint8_t     CMD_BIN_KEY_DOWN         = 0x01;
/** @brief Binary host-to-keyer opcode: release Rig KEY immediately (PTT enters hang). */
constexpr uint8_t     CMD_BIN_KEY_UP           = 0x02;
/** @brief Binary host-to-keyer emergency abort opcode (ASCII CAN, Ctrl-X). */
constexpr uint8_t     CMD_BIN_ABORT_CAN        = 0x18;
/** @brief Binary host-to-keyer emergency abort opcode (ASCII ESC). */
constexpr uint8_t     CMD_BIN_ABORT_ESC        = 0x1B;

/** @brief ESP32-S3 NVS flash namespace storing persistent mode, WPM, HID, and PTT settings. */
constexpr const char* NVS_NAMESPACE            = "kilokeyer_r1";

/** @} */  // end of usb_protocol

#endif  // KILOCW_KEYER_CONFIG_H
