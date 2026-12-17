/**
 * @file    config.h
 * @author  John Durham (KD8UFZ)
 * @brief   Rev 1.0 hardware pinout, timing constants, and USB identifiers for KiloKeyer.
 * @details Single source of truth for the ESP32-S3-DevKitC-1 Rev 1.0 composite USB-C CW
 *          keyer and audio hub. Every GPIO assignment here intentionally steers clear of
 *          ESP32-S3 boot-strapping pins (GPIO0, GPIO3, GPIO45, GPIO46) so plugged-in
 *          paddles, closed toggle switches, or optocoupler loads can never trap the MCU
 *          in ROM download mode or brown out flash voltage selection at power-on.
 *
 *          Hardware signal topology on the bench:
 *          - Upstream USB-C -> FE1.1s 4-port hub (U3) -> Port 1: ESP32-S3 OTG (GPIO19/20)
 *                                                     -> Port 2: CM108 16-bit/48kHz Audio
 *          - J1 (Paddle In) -> Mix 43 beads (FB1/FB2) + 10k pull-ups (R3/R4) + 100nF (C1/C2)
 *          - J2 (Rig Out)   -> Dual PC817 optocouplers (OK1 KEY, OK2 PTT) + Mix 43 (FB3/FB4)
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
 * @defgroup hardware_pins Rev 1.0 ESP32-S3 GPIO Pinout
 * @brief    Non-strapping GPIO assignments for panel toggles, RF-filtered paddles,
 *           optocoupler outputs, piezo sidetone, and front-panel status LED.
 * @{
 */
// ============================================================================

/**
 * @brief   Front-panel SPDT Mode Toggle switch (SW1) input pin.
 * @details Configured as INPUT_PULLUP. Flipping SW1 to GND (LOW) puts the standalone
 *          engine into Straight Key mode; leaving it open (HIGH) selects Iambic Mode A/B
 *          so you can switch between a brass pounder and dual-lever paddles in the field
 *          without touching a computer.
 */
constexpr int PIN_MODE_SW    = 4;

/**
 * @brief   Front-panel SPST Sidetone Mute switch (SW2) input pin.
 * @details Configured as INPUT_PULLUP. Grounding GPIO5 (LOW) enables the local piezo
 *          sidetone on LS1; opening the switch (HIGH) mutes LS1 immediately—handy when
 *          your transceiver's own built-in sidetone is already in your headphones.
 */
constexpr int PIN_MUTE_SW    = 5;

/**
 * @brief   3.5 mm TRS Paddle Tip input (Dit / Straight Key) on J1.
 * @details Wired through Fair-Rite Mix 43 ferrite bead FB1, stiffened by an external
 *          10 kOhm pull-up (R3) to 3.3V and shunted by a 100 nF RF bypass cap (C1) right
 *          at the jack. The external 10 kOhm pull-up is much stiffer than the ESP32-S3's
 *          ~45 kOhm internal pull-up, preventing nearby QRP antenna RF from falsely
 *          triggering dits. Active-LOW when the paddle closes to USB ground.
 */
constexpr int PIN_KEY_DIT    = 6;

/**
 * @brief   3.5 mm TRS Paddle Ring input (Dah) on J1.
 * @details Mirrors PIN_KEY_DIT's RF-hardened front end: J1 Ring -> FB2 (Mix 43) ->
 *          10 kOhm external pull-up (R4) + 100 nF bypass cap (C2) to GND_USB. Active-LOW.
 */
constexpr int PIN_KEY_DAH    = 7;

/**
 * @brief   Isolated Rig KEY output driving optocoupler OK1 (PC817/EL817).
 * @details Pulling GPIO10 HIGH pushes ~10 mA through R1 (220 Ohm) into OK1's IR LED
 *          (Vf ~1.2V -> (3.3V - 1.2V) / 220 Ohm ~= 9.5 mA), saturating the isolated
 *          phototransistor to short J2 Tip to J2 Sleeve (GND_RIG) without sharing USB
 *          ground with the transceiver.
 */
constexpr int PIN_RIG_KEY    = 10;

/**
 * @brief   Isolated Rig PTT output driving optocoupler OK2 (PC817/EL817).
 * @details Pulling GPIO11 HIGH drives ~9.5 mA through R2 (220 Ohm) into OK2's LED,
 *          closing J2 Ring to J2 Sleeve (GND_RIG). Asserted ahead of/in sync with KEY
 *          and held through the configurable PTT hang tail so T/R relays don't chatter
 *          between Morse elements.
 */
constexpr int PIN_RIG_PTT    = 11;

/**
 * @brief   LEDC PWM sidetone output driving passive piezo transducer LS1.
 * @details Routed through 1 kOhm trim pot R5 so you can dial in a comfortable bench
 *          volume on the 5V passive piezo without clipping GPIO14's 3.3V output stage.
 */
constexpr int PIN_SIDETONE   = 14;

/**
 * @brief   Front-panel TX/Status indicator LED (LED1) output pin.
 * @details Active-HIGH through a 330 Ohm series resistor (~6 mA). Mirrors real-time
 *          key-down state on OK1 so you can verify keying visually during bench bring-up
 *          even with no transceiver connected.
 */
constexpr int PIN_STATUS_LED = 15;

// NOTE: GPIO19 (USB_D-) and GPIO20 (USB_D+) are hard-wired to Port 1 of the internal
// FE1.1s USB 2.0 hub (U3) for native ESP32-S3 TinyUSB OTG communication. Never assign
// any peripheral or GPIO function to GPIO19 or GPIO20.

/** @} */  // end of hardware_pins

// ============================================================================
/**
 * @defgroup timing_constants Keyer Timing, Debounce & Safety Limits
 * @brief    Microsecond/millisecond timing windows, PARIS WPM bounds, LEDC PWM
 *           sidetone parameters, and the 10-second stuck-key hardware safety guard.
 * @{
 */
// ============================================================================

/**
 * @brief   Software debounce window for mechanical paddle contacts, in microseconds.
 * @details Combined with the external 10 kOhm / 100 nF RC filter on J1 (tau = 1 ms),
 *          a 5 ms (5000 us) software stability window cleanly rejects contact chatter on
 *          magnetic or leaf-spring paddles while staying well below a single dit at
 *          60 WPM (20 ms dit), so keying never feels sluggish.
 */
constexpr uint32_t DEBOUNCE_US           = 5000UL;

/**
 * @brief   Software debounce window for front-panel toggle switches (SW1/SW2), in ms.
 * @details Mechanical miniature toggles bounce longer than precision paddles; 20 ms
 *          guarantees a single clean state flip without transient mode glitches.
 */
constexpr uint32_t SWITCH_DEBOUNCE_MS    = 20UL;

/** @brief Default standalone keyer speed in WPM (PARIS standard: dit = 1200 ms / WPM). */
constexpr uint8_t  DEFAULT_WPM           = 18;
/** @brief Minimum allowed keyer speed in WPM (prevents absurdly long element timers). */
constexpr uint8_t  MIN_WPM               = 5;
/** @brief Maximum allowed keyer speed in WPM (20 ms dit ceiling). */
constexpr uint8_t  MAX_WPM               = 60;

/** @brief Default local piezo sidetone frequency in Hz (pleasant mid-band CW pitch). */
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

/**
 * @brief   Default PTT hang tail in milliseconds after KEY releases.
 * @details Holds OK2 closed for 250 ms after the last element ends so rigs without
 *          full QSK break-in don't drop out of TX between characters.
 */
constexpr uint16_t DEFAULT_PTT_HANG_MS   = 250;
/** @brief Maximum configurable PTT hang tail in milliseconds (2.0 seconds). */
constexpr uint16_t MAX_PTT_HANG_MS       = 2000;

/**
 * @brief   Hard stuck-key safety watchdog threshold in milliseconds (10 seconds).
 * @warning If OK1 remains continuously keyed for 10,000 ms—whether due to a crashed host
 *          PC, a severed USB cable mid-TX, or a shorted paddle cable—the firmware forces
 *          OK1 and OK2 open to protect QRP transmitter PA finals from overheating.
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

/**
 * @brief   Canonical handshake response expected by the kilodelta8/KiloCW serial driver.
 * @details Returned verbatim (plus newline) on `ID?` or legacy `\x01ID?` queries so
 *          KiloCW can auto-discover the keyer among multiple USB serial ports.
 */
constexpr const char* KILOCW_USB_ID_STRING     = "KILOCW_KEYER_V1:HB1B";

/** @brief USB product descriptor string shown in macOS/Linux/Windows device lists. */
constexpr const char* USB_PRODUCT_NAME         = "KiloKeyer Rev1";

/** @brief USB manufacturer descriptor string exposed by TinyUSB. */
constexpr const char* USB_MANUFACTURER_NAME    = "John Durham (KD8UFZ)";

/**
 * @brief   USB bMaxPower descriptor value in milliamps.
 * @details Declaring 90 mA (<100 mA low-power threshold) keeps iOS, iPadOS, and Android
 *          hosts from rejecting the composite device with an "accessory requires too much
 *          power" popup during portable/field operation.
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

/** @brief ESP32-S3 NVS flash namespace storing persistent WPM, HID, and PTT settings. */
constexpr const char* NVS_NAMESPACE            = "kilokeyer_r1";

/** @} */  // end of usb_protocol

#endif  // KILOCW_KEYER_CONFIG_H
