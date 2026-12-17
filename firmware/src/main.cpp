/**
 * @file    main.cpp
 * @author  John Durham (KD8UFZ)
 * @brief   Multi-mode TinyUSB composite firmware for KiloKeyer Rev 1.0 (ESP32-S3).
 * @details Core firmware for the ESP32-S3-DevKitC-1 inside the KiloKeyer Rev 1.0
 *          composite USB-C CW keyer and audio interface. Runs a zero-blocking main
 *          loop on the native TinyUSB OTG port (GPIO19/20 -> internal FE1.1s hub Port 1)
 *          providing three concurrent capabilities:
 *          1. **KiloCW Serial Protocol (`USBCDC`):** Replies `KILOCW_KEYER_V1:HB1B` on
 *             identification queries, executes sub-millisecond binary `0x01` (Key Down)
 *             and `0x02` (Key Up) rig keying, and enforces a hard 10-second stuck-key
 *             safety watchdog to protect QRP transmitter finals.
 *          2. **USB HID Keyboard (`USBHIDKeyboard`):** Mirrors debounced Dit/Straight
 *             and Dah paddle closures to `[` / `]` or `LEFT_CTRL` / `RIGHT_CTRL` for
 *             VBand, Vail, and MorseChat without blocking isolated transceiver keying.
 *          3. **Standalone Hardware Keyer Engine:** Reads SW1 (GPIO4) to select Straight
 *             Key vs. Iambic Mode A/B, drives isolated optocouplers OK1 (KEY, GPIO10)
 *             and OK2 (PTT, GPIO11 with configurable hang tail), mirrors TX on LED1
 *             (GPIO15), and generates a 650 Hz LEDC PWM piezo sidetone on LS1 (GPIO14)
 *             gated by SW2 (GPIO5).
 *
 * @note    All timing uses wrap-safe unsigned subtraction on `micros()` and `millis()`,
 *          so the keyer runs continuously past the 71-minute `micros()` 32-bit rollover
 *          without dropping a single dit or locking up.
 * @license SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <Arduino.h>
#include <Preferences.h>
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// Support both PlatformIO (-Ifirmware/include) and direct Arduino IDE builds from firmware/.
#if __has_include("config.h")
  #include "config.h"
#else
  #include "../include/config.h"
#endif

/**
 * @def     KILOKEYER_TINYUSB_COMPOSITE
 * @brief   Compile-time toggle enabling the ESP32-S3 native TinyUSB composite stack.
 * @details When `ARDUINO_USB_MODE=0` (USB-OTG TinyUSB mode), the ESP32-S3 enumerates
 *          simultaneously as a CDC serial port and a standard HID keyboard. Falling back
 *          to `0` (Hardware CDC/JTAG mode) compiles cleanly on UART-only bench setups.
 */
#if defined(ARDUINO_USB_MODE) && (ARDUINO_USB_MODE == 0)
  #define KILOKEYER_TINYUSB_COMPOSITE 1
  #include "USB.h"
  #include "USBCDC.h"
  #include "USBHIDKeyboard.h"
#else
  #define KILOKEYER_TINYUSB_COMPOSITE 0
#endif

// ============================================================================
/**
 * @defgroup runtime_state Configuration, Types & Runtime State
 * @brief    Persistent NVS configuration structs, state-machine enums, and
 *           global hardware state trackers.
 * @{
 */
// ============================================================================

/**
 * @brief   Selects squeeze-release behavior when SW1 is in Iambic mode (HIGH).
 * @details Mode A and Mode B differ only when both paddles are squeezed and then
 *          released simultaneously during an element; both are standard in ham keyers.
 */
enum class IambicVariant : uint8_t {
  ModeA = 0,  ///< Cancels opposite-element memory as soon as both paddles open.
  ModeB = 1,  ///< Completes one final alternating element after a simultaneous squeeze release.
};

/**
 * @brief   Selects which USB HID keyboard scancodes mirror Dit and Dah paddles.
 * @details Allows seamless practice on VBand, Vail, and browser CW sites without
 *          re-flashing firmware; selectable live over USB CDC (`HID:BRACKET|CTRL|OFF`).
 */
enum class HidKeyMap : uint8_t {
  Brackets = 0,  ///< '[' (Dit/Straight) and ']' (Dah) — VBand / web CW keyers.
  Ctrl     = 1,  ///< LEFT_CTRL (Dit/Straight) and RIGHT_CTRL (Dah) — VBand / Vail adapter.
  Off      = 2,  ///< Suppresses USB HID keystrokes while keeping rig and serial active.
};

/**
 * @brief   User-configurable keyer settings persisted across power cycles in ESP32-S3 NVS.
 */
struct KeyerConfig {
  uint8_t       wpm          = DEFAULT_WPM;          ///< Standalone speed in WPM (5..60).
  IambicVariant iambic_mode  = IambicVariant::ModeB; ///< Iambic Mode A or Mode B when SW1=HIGH.
  HidKeyMap     hid_map      = HidKeyMap::Brackets;  ///< USB HID paddle keycode mapping.
  uint16_t      ptt_hang_ms  = DEFAULT_PTT_HANG_MS;  ///< OK2 PTT hold tail after key-up (ms).
  uint16_t      sidetone_hz  = DEFAULT_SIDETONE_HZ;  ///< LS1 LEDC PWM sidetone frequency (Hz).
  bool          paddle_swap  = false;                ///< false: Tip=Dit/Ring=Dah; true: swapped.
};

/**
 * @brief   Per-pin software debounce tracker for active-LOW paddles and panel toggles.
 * @details Tracks both the instantaneous raw reading and the last-accepted stable state
 *          against a microsecond timestamp so contact chatter cannot leak into key timing.
 */
struct DebouncedInput {
  int      pin;             ///< ESP32-S3 GPIO number configured with INPUT_PULLUP.
  bool     raw_active;      ///< Instantaneous sampled state (true when pin reads LOW).
  bool     stable_active;   ///< Debounced state exposed to the keyer and switch logic.
  uint32_t last_change_us;  ///< `micros()` timestamp of the most recent raw edge.
};

/**
 * @brief   Element-generation states for the standalone Iambic A/B keyer engine.
 */
enum class KeyerState : uint8_t {
  Idle,             ///< No element active; ready to start Dit or Dah immediately.
  SendingDit,       ///< Key-down for 1 dit unit (`1200000 / WPM` microseconds).
  SendingDah,       ///< Key-down for 3 dit units (`3 * dit_us`).
  InterElementGap,  ///< Mandatory 1-dit key-up spacing between elements in a character.
};

// ============================================================================
// USB Stack Objects & Global State Instances
// ============================================================================

#if KILOKEYER_TINYUSB_COMPOSITE
/** @brief Native TinyUSB CDC virtual COM port for KiloCW binary keying and ASCII commands. */
static USBCDC         UsbSerial;
/** @brief Native TinyUSB HID boot-compatible keyboard for VBand/Vail/MorseChat paddles. */
static USBHIDKeyboard UsbKeyboard;
/**
 * @def   HOST_SERIAL
 * @brief Active serial stream alias (routes to TinyUSB `UsbSerial` in composite builds).
 */
#define HOST_SERIAL UsbSerial
#else
/**
 * @def   HOST_SERIAL
 * @brief Fallback serial stream alias when compiled without TinyUSB composite mode.
 */
#define HOST_SERIAL Serial
#endif

/** @brief ESP32-S3 NVS Preferences handle for saving/loading `KeyerConfig`. */
static Preferences g_prefs;
/** @brief Live in-RAM copy of user settings loaded from NVS at boot. */
static KeyerConfig g_cfg;

/** @brief Debounced Dit / Straight Key paddle input (GPIO6, J1 Tip). */
static DebouncedInput g_in_dit     = {PIN_KEY_DIT, false, false, 0};
/** @brief Debounced Dah paddle input (GPIO7, J1 Ring). */
static DebouncedInput g_in_dah     = {PIN_KEY_DAH, false, false, 0};
/** @brief Debounced SW1 Mode Toggle input (GPIO4: LOW=Straight, HIGH=Iambic). */
static DebouncedInput g_in_mode_sw = {PIN_MODE_SW, false, false, 0};
/** @brief Debounced SW2 Sidetone Mute Toggle input (GPIO5: LOW=Active, HIGH=Muted). */
static DebouncedInput g_in_mute_sw = {PIN_MUTE_SW, false, false, 0};

// Keying source flags are OR-combined in apply_rig_outputs() so host serial TX and
// physical paddles remain instantly responsive without fighting over GPIO10/GPIO11.
static bool     g_host_key_down    = false;  ///< True while host holds binary 0x01 Key Down.
static bool     g_paddle_key_down  = false;  ///< True while standalone keyer/straight key is down.
static bool     g_rig_key_active   = false;  ///< Current physical drive state of OK1 (GPIO10).
static bool     g_rig_ptt_active   = false;  ///< Current physical drive state of OK2 (GPIO11).
static bool     g_sidetone_active  = false;  ///< Current LEDC PWM active state on LS1 (GPIO14).
static uint32_t g_key_down_since   = 0;      ///< `millis()` start time for 10s safety watchdog.
static uint32_t g_ptt_release_at   = 0;      ///< `millis()` deadline for OK2 PTT hang release.
static bool     g_watchdog_tripped = false;  ///< Latches true after 10s fault until inputs clear.

static KeyerState g_keyer_state    = KeyerState::Idle;  ///< Current Iambic FSM state.
static uint32_t   g_keyer_deadline = 0;                 ///< `micros()` end time of current element/gap.
static bool       g_dit_latched    = false;             ///< Squeeze memory: dit queued during dah.
static bool       g_dah_latched    = false;             ///< Squeeze memory: dah queued during dit.
static bool       g_last_was_dit   = false;             ///< Tracks last element for squeeze alternation.

// Shadow state for USB HID keys prevents flooding the host with duplicate HID reports
// on every pass of loop(), keeping USB bus overhead near zero.
static bool g_hid_dit_held = false;  ///< True while Dit HID scancode is currently pressed.
static bool g_hid_dah_held = false;  ///< True while Dah HID scancode is currently pressed.

static char   g_cmd_buf[96];  ///< Line buffer accumulating newline-terminated ASCII commands.
static size_t g_cmd_len = 0;  ///< Current byte count inside `g_cmd_buf`.

/** @} */  // end of runtime_state

// ============================================================================
/**
 * @defgroup timing_nvs Timing & NVS Persistence
 * @brief    PARIS element timing math and non-volatile flash storage helpers.
 * @{
 */
// ============================================================================

/**
 * @brief   Computes one Morse dit duration in microseconds from the configured WPM.
 * @details Uses the international PARIS standard (50 dit units per word, so
 *          `dit_ms = 1200 / WPM`, or `1200000 / WPM` microseconds). Clamps WPM to
 *          `[MIN_WPM, MAX_WPM]` defensively so a corrupted NVS value can never divide
 *          by zero or stall the state machine.
 * @return  Duration of one dit element in microseconds.
 */
static inline uint32_t dit_duration_us() {
  const uint32_t wpm = (g_cfg.wpm < MIN_WPM) ? MIN_WPM
                     : ((g_cfg.wpm > MAX_WPM) ? MAX_WPM : g_cfg.wpm);
  return 1200000UL / wpm;
}

/**
 * @brief   Persists the active `g_cfg` settings into ESP32-S3 NVS flash.
 * @details Opens `NVS_NAMESPACE` in read-write mode, writes only when the user updates
 *          a setting via serial command (protecting flash wear life), and closes cleanly.
 * @note    Called exclusively from serial command handlers, never inside the fast loop.
 */
static void save_config_nvs() {
  g_prefs.begin(NVS_NAMESPACE, false);
  g_prefs.putUChar("wpm",       g_cfg.wpm);
  g_prefs.putUChar("iambic",    static_cast<uint8_t>(g_cfg.iambic_mode));
  g_prefs.putUChar("hid_map",   static_cast<uint8_t>(g_cfg.hid_map));
  g_prefs.putUShort("ptt_hang", g_cfg.ptt_hang_ms);
  g_prefs.putUShort("tone_hz",  g_cfg.sidetone_hz);
  g_prefs.putBool("swap",       g_cfg.paddle_swap);
  g_prefs.end();
}

/**
 * @brief   Loads saved keyer settings from ESP32-S3 NVS flash at boot.
 * @details Falls back to Rev 1.0 factory defaults (`18 WPM`, `Mode B`, `Brackets`,
 *          `250 ms` PTT hang, `650 Hz` sidetone) on a blank chip, and range-checks
 *          every value so out-of-range flash data can never put the keyer in a bad state.
 */
static void load_config_nvs() {
  g_prefs.begin(NVS_NAMESPACE, true);
  g_cfg.wpm         = g_prefs.getUChar("wpm", DEFAULT_WPM);
  const uint8_t iam = g_prefs.getUChar("iambic", static_cast<uint8_t>(IambicVariant::ModeB));
  const uint8_t hid = g_prefs.getUChar("hid_map", static_cast<uint8_t>(HidKeyMap::Brackets));
  g_cfg.ptt_hang_ms = g_prefs.getUShort("ptt_hang", DEFAULT_PTT_HANG_MS);
  g_cfg.sidetone_hz = g_prefs.getUShort("tone_hz", DEFAULT_SIDETONE_HZ);
  g_cfg.paddle_swap = g_prefs.getBool("swap", false);
  g_prefs.end();

  // Sanity-clamp all loaded fields in case NVS was partially erased or migrated.
  if (g_cfg.wpm < MIN_WPM || g_cfg.wpm > MAX_WPM) g_cfg.wpm = DEFAULT_WPM;
  if (iam <= static_cast<uint8_t>(IambicVariant::ModeB)) {
    g_cfg.iambic_mode = static_cast<IambicVariant>(iam);
  }
  if (hid <= static_cast<uint8_t>(HidKeyMap::Off)) {
    g_cfg.hid_map = static_cast<HidKeyMap>(hid);
  }
  if (g_cfg.ptt_hang_ms > MAX_PTT_HANG_MS) g_cfg.ptt_hang_ms = DEFAULT_PTT_HANG_MS;
  if (g_cfg.sidetone_hz < MIN_SIDETONE_HZ || g_cfg.sidetone_hz > MAX_SIDETONE_HZ) {
    g_cfg.sidetone_hz = DEFAULT_SIDETONE_HZ;
  }
}

/** @} */  // end of timing_nvs

// ============================================================================
/**
 * @defgroup hardware_actuators Hardware Actuators, HID & Safety Watchdog
 * @brief    LEDC PWM piezo sidetone, USB HID keyboard emitter, isolated OK1/OK2
 *           optocoupler driver, PTT hang timer, and 10-second stuck-key watchdog.
 * @{
 */
// ============================================================================

/**
 * @brief   Configures ESP32-S3 LEDC hardware PWM on `PIN_SIDETONE` (GPIO14).
 * @details Starts with 0% duty cycle so the piezo stays dead quiet during boot.
 *          Uses a compile-time version guard to support both Arduino-ESP32 v2.x
 *          (`ledcSetup`/`ledcAttachPin`) and v3.x (`ledcAttach`) seamlessly.
 */
static void sidetone_init() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  // Arduino-ESP32 core 3.x unified pin-based LEDC API.
  ledcAttach(PIN_SIDETONE, g_cfg.sidetone_hz, SIDETONE_LEDC_RES_BIT);
  ledcWrite(PIN_SIDETONE, 0);
#else
  // Arduino-ESP32 core 2.x channel-based LEDC API (PlatformIO default).
  ledcSetup(SIDETONE_LEDC_CHANNEL, g_cfg.sidetone_hz, SIDETONE_LEDC_RES_BIT);
  ledcAttachPin(PIN_SIDETONE, SIDETONE_LEDC_CHANNEL);
  ledcWrite(SIDETONE_LEDC_CHANNEL, 0);
#endif
}

/**
 * @brief   Starts or silences the local piezo sidetone on LS1, gated by SW2.
 * @details Hardware toggle SW2 (`PIN_MUTE_SW`, GPIO5) is active-LOW when unmuted.
 *          Short-circuits if the requested state already matches `g_sidetone_active`
 *          so we don't re-program the LEDC timer peripheral on every `loop()` tick
 *          (which would cause audible phase clicks in the piezo).
 * @param[in] key_down  True when either the host or paddle is actively keying.
 */
static void set_sidetone_output(bool key_down) {
  const bool unmuted = g_in_mute_sw.stable_active;  // LOW on GPIO5 == Sidetone Active.
  const bool want_on = key_down && unmuted;
  if (want_on == g_sidetone_active) return;

  g_sidetone_active = want_on;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  if (want_on) {
    ledcChangeFrequency(PIN_SIDETONE, g_cfg.sidetone_hz, SIDETONE_LEDC_RES_BIT);
    ledcWrite(PIN_SIDETONE, SIDETONE_LEDC_DUTY);
  } else {
    ledcWrite(PIN_SIDETONE, 0);
  }
#else
  if (want_on) {
    // ledcWriteTone sets a clean 50% duty square wave at the requested frequency.
    ledcWriteTone(SIDETONE_LEDC_CHANNEL, g_cfg.sidetone_hz);
  } else {
    ledcWrite(SIDETONE_LEDC_CHANNEL, 0);
  }
#endif
}

/**
 * @brief   Releases any held USB HID keyboard keys and clears local shadow flags.
 * @details Called on emergency abort, watchdog trip, or when the user switches HID
 *          profiles over serial so a key can never stay stuck down on the host OS.
 */
static void release_all_hid_keys() {
#if KILOKEYER_TINYUSB_COMPOSITE
  if (g_hid_dit_held || g_hid_dah_held) {
    UsbKeyboard.releaseAll();
  }
#endif
  g_hid_dit_held = false;
  g_hid_dah_held = false;
}

/**
 * @brief   Mirrors debounced Dit and Dah paddle states to USB HID Keyboard reports.
 * @details Runs in parallel with the standalone rig keyer so browser platforms like
 *          VBand, Vail, and MorseChat receive zero-latency raw paddle presses without
 *          blocking isolated transceiver keying on OK1/OK2. Only sends USB HID reports
 *          on state transitions to avoid saturating the USB interrupt endpoint.
 * @param[in] dit_down  True when the logical Dit (or Straight Key) paddle is closed.
 * @param[in] dah_down  True when the logical Dah paddle is closed.
 */
static void update_hid_paddles(bool dit_down, bool dah_down) {
  if (g_cfg.hid_map == HidKeyMap::Off) {
    release_all_hid_keys();
    return;
  }

#if KILOKEYER_TINYUSB_COMPOSITE
  const uint8_t dit_kc = (g_cfg.hid_map == HidKeyMap::Ctrl) ? KEY_LEFT_CTRL  : '[';
  const uint8_t dah_kc = (g_cfg.hid_map == HidKeyMap::Ctrl) ? KEY_RIGHT_CTRL : ']';

  // Edge-detect each paddle independently so squeezing both keys reports cleanly.
  if (dit_down != g_hid_dit_held) {
    g_hid_dit_held = dit_down;
    if (dit_down) UsbKeyboard.press(dit_kc);
    else          UsbKeyboard.release(dit_kc);
  }
  if (dah_down != g_hid_dah_held) {
    g_hid_dah_held = dah_down;
    if (dah_down) UsbKeyboard.press(dah_kc);
    else          UsbKeyboard.release(dah_kc);
  }
#else
  g_hid_dit_held = dit_down;
  g_hid_dah_held = dah_down;
#endif
}

/**
 * @brief   Immediately drops all rig outputs, sidetone, LED, and HID keys to safe idle.
 * @details Clears both host and paddle keying flags, resets the Iambic state machine
 *          and squeeze latches, and drives GPIO10 (OK1) and GPIO11 (OK2) LOW so the
 *          connected transceiver immediately returns to receive.
 * @warning Invoked by the 10-second stuck-key watchdog and `0x18`/`0x1B` abort opcodes.
 */
static void emergency_key_up() {
  g_host_key_down   = false;
  g_paddle_key_down = false;
  g_rig_key_active  = false;
  g_rig_ptt_active  = false;
  g_keyer_state     = KeyerState::Idle;
  g_dit_latched     = false;
  g_dah_latched     = false;

  digitalWrite(PIN_RIG_KEY, LOW);
  digitalWrite(PIN_RIG_PTT, LOW);
  digitalWrite(PIN_STATUS_LED, LOW);
  set_sidetone_output(false);
  release_all_hid_keys();
}

/**
 * @brief   Synchronizes physical outputs (OK1, OK2, LED1, LS1) with keyer state.
 * @details OR-combines `g_host_key_down` and `g_paddle_key_down`, asserts OK2 (PTT)
 *          ahead of/with OK1 (KEY) on key-down, holds OK2 through `g_cfg.ptt_hang_ms`
 *          after key-up to prevent T/R relay chatter, and enforces the hard 10-second
 *          (`STUCK_KEY_WATCHDOG_MS`) safety cutoff.
 * @warning Once the 10-second watchdog trips, all keying stays locked out until both
 *          serial and physical paddle inputs return to idle, preventing rapid re-keying
 *          on a shorted cable.
 */
static void apply_rig_outputs() {
  const uint32_t now_ms = millis();
  const bool requested  = g_host_key_down || g_paddle_key_down;

  // Stay latched safe after a watchdog trip until the fault condition actually clears.
  if (g_watchdog_tripped) {
    if (!requested) {
      g_watchdog_tripped = false;
    }
    return;
  }

  if (requested) {
    if (!g_rig_key_active) {
      // Pull GPIO11 HIGH first (~9.5 mA into OK2 LED) so rig PTT closes ahead of RF key.
      if (!g_rig_ptt_active) {
        g_rig_ptt_active = true;
        digitalWrite(PIN_RIG_PTT, HIGH);
      }
      // Pull GPIO10 HIGH (~9.5 mA into OK1 LED) to close isolated J2 Tip-to-Sleeve.
      g_rig_key_active = true;
      g_key_down_since = now_ms;
      digitalWrite(PIN_RIG_KEY, HIGH);
      digitalWrite(PIN_STATUS_LED, HIGH);
    }
    set_sidetone_output(true);

    // Hard 10-second stuck-key safety guard: protect QRP PA transistors if host hangs.
    if ((now_ms - g_key_down_since) >= STUCK_KEY_WATCHDOG_MS) {
      emergency_key_up();
      g_watchdog_tripped = true;
      HOST_SERIAL.print("ERR:WATCHDOG_KEY_UP\n");
    }
  } else {
    if (g_rig_key_active) {
      // Release OK1 (KEY) immediately, then start the PTT hang tail countdown.
      g_rig_key_active = false;
      digitalWrite(PIN_RIG_KEY, LOW);
      digitalWrite(PIN_STATUS_LED, LOW);
      g_ptt_release_at = now_ms + g_cfg.ptt_hang_ms;
    }
    set_sidetone_output(false);

    // Drop OK2 (PTT) once the hang tail expires (signed diff handles millis() wrap).
    if (g_rig_ptt_active && static_cast<int32_t>(now_ms - g_ptt_release_at) >= 0) {
      g_rig_ptt_active = false;
      digitalWrite(PIN_RIG_PTT, LOW);
    }
  }
}

/** @} */  // end of hardware_actuators

// ============================================================================
/**
 * @defgroup paddle_engine Debounced Inputs & Standalone Iambic Keyer Engine
 * @brief    Microsecond-resolution software debounce and Straight / Iambic Mode A/B
 *           element generator driven by J1 paddles and panel toggle SW1.
 * @{
 */
// ============================================================================

/**
 * @brief   Updates one active-LOW debounced GPIO channel using a stability timer.
 * @details Any raw transition resets `last_change_us`; `stable_active` only updates
 *          after the pin holds steady for the full `window_us` interval. This rejects
 *          both mechanical contact bounce and brief HF RF spikes on J1.
 * @param[in,out] in         Reference to the `DebouncedInput` struct to update.
 * @param[in]     now_us     Current `micros()` timestamp in microseconds.
 * @param[in]     window_us  Required stability window in microseconds (e.g. 5000 us).
 */
static void update_debounced_input(DebouncedInput& in, uint32_t now_us, uint32_t window_us) {
  const bool raw = (digitalRead(in.pin) == LOW);
  if (raw != in.raw_active) {
    in.raw_active     = raw;
    in.last_change_us = now_us;
  } else if ((now_us - in.last_change_us) >= window_us) {
    in.stable_active = raw;
  }
}

/**
 * @brief   Samples and debounces all four hardware inputs on every `loop()` iteration.
 * @details Paddles (`GPIO6`, `GPIO7`) use the tight 5 ms (`DEBOUNCE_US`) window for
 *          crisp high-speed CW; panel toggles (`GPIO4`, `GPIO5`) use 20 ms to suppress
 *          heavier toggle-lever bounce.
 */
static void poll_hardware_inputs() {
  const uint32_t now_us = micros();
  update_debounced_input(g_in_dit,     now_us, DEBOUNCE_US);
  update_debounced_input(g_in_dah,     now_us, DEBOUNCE_US);
  update_debounced_input(g_in_mode_sw, now_us, SWITCH_DEBOUNCE_MS * 1000UL);
  update_debounced_input(g_in_mute_sw, now_us, SWITCH_DEBOUNCE_MS * 1000UL);
}

/**
 * @brief   Advances the standalone Straight Key / Iambic Mode A/B state machine.
 * @details Applies optional Dit/Dah swap, mirrors raw paddle closures to USB HID
 *          without blocking rig keying, and then either passes contacts straight through
 *          (when SW1 is LOW) or steps the microsecond-timed Iambic A/B state machine
 *          (when SW1 is HIGH).
 * @note    Must be called continuously from `loop()` with zero `delay()` calls so
 *          element timing stays accurate to better than +/- 100 microseconds.
 */
static void service_paddle_keyer() {
  const bool dit_in = g_cfg.paddle_swap ? g_in_dah.stable_active : g_in_dit.stable_active;
  const bool dah_in = g_cfg.paddle_swap ? g_in_dit.stable_active : g_in_dah.stable_active;

  // Always update USB HID paddles in parallel so web keyers work alongside the rig.
  update_hid_paddles(dit_in, dah_in);

  // SW1 (GPIO4) active-LOW = Straight Key mode: either Tip or Ring keys directly,
  // supporting both mono TS straight keys (Ring grounded/open) and TRS paddles.
  if (g_in_mode_sw.stable_active) {
    g_keyer_state     = KeyerState::Idle;
    g_dit_latched     = false;
    g_dah_latched     = false;
    g_paddle_key_down = dit_in || dah_in;
    return;
  }

  // SW1 HIGH = Iambic Mode A/B state machine.
  const uint32_t now_us = micros();
  const uint32_t dit_us = dit_duration_us();

  // Sample opposite paddle during an active element to capture squeeze memory.
  if (g_keyer_state == KeyerState::SendingDit && dah_in) {
    g_dah_latched = true;
  } else if (g_keyer_state == KeyerState::SendingDah && dit_in) {
    g_dit_latched = true;
  }

  switch (g_keyer_state) {
    case KeyerState::Idle: {
      bool start_dit = false;
      bool start_dah = false;

      if (dit_in && dah_in) {
        // Both paddles squeezed: strictly alternate against the previous element.
        start_dit = !g_last_was_dit;
        start_dah = g_last_was_dit;
      } else if (dit_in || g_dit_latched) {
        start_dit = true;
      } else if (dah_in || g_dah_latched) {
        start_dah = true;
      }

      if (start_dit) {
        g_dit_latched     = false;
        g_last_was_dit    = true;
        g_paddle_key_down = true;
        g_keyer_state     = KeyerState::SendingDit;
        g_keyer_deadline  = now_us + dit_us;
      } else if (start_dah) {
        g_dah_latched     = false;
        g_last_was_dit    = false;
        g_paddle_key_down = true;
        g_keyer_state     = KeyerState::SendingDah;
        g_keyer_deadline  = now_us + (3UL * dit_us);
      }
      break;
    }

    case KeyerState::SendingDit:
    case KeyerState::SendingDah: {
      // Signed delta keeps deadline checks immune to 32-bit micros() wraparound.
      if (static_cast<int32_t>(now_us - g_keyer_deadline) < 0) return;

      g_paddle_key_down = false;

      // Classic Mode A vs Mode B split: Mode A clears squeeze memory on release,
      // while Mode B preserves the latched opposite element for one extra stroke.
      if (g_cfg.iambic_mode == IambicVariant::ModeA && !dit_in && !dah_in) {
        g_dit_latched = false;
        g_dah_latched = false;
      }

      // Enforce mandatory 1-dit inter-element space before starting the next stroke.
      g_keyer_state    = KeyerState::InterElementGap;
      g_keyer_deadline = now_us + dit_us;
      break;
    }

    case KeyerState::InterElementGap: {
      if (static_cast<int32_t>(now_us - g_keyer_deadline) < 0) return;
      g_keyer_state = KeyerState::Idle;
      break;
    }
  }
}

/** @} */  // end of paddle_engine

// ============================================================================
/**
 * @defgroup serial_protocol KiloCW TinyUSB CDC Serial Protocol
 * @brief    Sub-millisecond binary keying (`0x01`/`0x02`) and newline-terminated
 *           ASCII configuration/handshake commands (`ID?`, `WPM:`, `HID:`, etc.).
 * @{
 */
// ============================================================================

/**
 * @brief   Converts a `HidKeyMap` enum value into its human-readable protocol token.
 * @param[in] m  Active USB HID key mapping enum.
 * @return  Null-terminated static string (`"BRACKET"`, `"CTRL"`, or `"OFF"`).
 */
static const char* hid_map_name(HidKeyMap m) {
  switch (m) {
    case HidKeyMap::Brackets: return "BRACKET";
    case HidKeyMap::Ctrl:     return "CTRL";
    case HidKeyMap::Off:      return "OFF";
  }
  return "BRACKET";
}

/**
 * @brief   Executes a single newline-terminated ASCII control command from USB CDC.
 * @details Supports `ID?` (returns `KILOCW_KEYER_V1:HB1B`), `PING`, `STATUS?`, `ABORT`,
 *          `WPM:<5-60>`, `IAMBIC:<A|B>`, `HID:<BRACKET|CTRL|OFF>`, `PTT_HANG:<0-2000>`,
 *          `TONE:<300-1200>`, and `SWAP:<0|1>`. Configuration updates persist to NVS
 *          immediately and echo an `OK:...` confirmation line back to the host.
 * @param[in] cmd  Null-terminated ASCII command string (CR/LF already stripped).
 */
static void handle_text_command(const char* cmd) {
  if (cmd[0] == '\0') return;

  // Handshake query used by kilodelta8/KiloCW to identify the keyer port.
  if (strcmp(cmd, "ID?") == 0) {
    HOST_SERIAL.printf("%s\n", KILOCW_USB_ID_STRING);
    return;
  }
  if (strcmp(cmd, "PING") == 0) {
    HOST_SERIAL.print("PONG\n");
    return;
  }
  if (strcmp(cmd, "STATUS?") == 0) {
    HOST_SERIAL.printf(
        "STATUS:ID=%s;WPM=%u;SW1=%s;IAMBIC=%s;HID=%s;PTT_HANG=%u;TONE=%u;MUTE=%d;SWAP=%d\n",
        KILOCW_USB_ID_STRING,
        static_cast<unsigned>(g_cfg.wpm),
        g_in_mode_sw.stable_active ? "STRAIGHT" : "IAMBIC",
        (g_cfg.iambic_mode == IambicVariant::ModeA) ? "A" : "B",
        hid_map_name(g_cfg.hid_map),
        static_cast<unsigned>(g_cfg.ptt_hang_ms),
        static_cast<unsigned>(g_cfg.sidetone_hz),
        g_in_mute_sw.stable_active ? 0 : 1,
        g_cfg.paddle_swap ? 1 : 0);
    return;
  }
  if (strcmp(cmd, "ABORT") == 0) {
    emergency_key_up();
    return;
  }
  if (strncmp(cmd, "WPM:", 4) == 0) {
    int val = atoi(cmd + 4);
    if (val < MIN_WPM) val = MIN_WPM;
    if (val > MAX_WPM) val = MAX_WPM;
    g_cfg.wpm = static_cast<uint8_t>(val);
    save_config_nvs();
    HOST_SERIAL.printf("OK:WPM=%u\n", static_cast<unsigned>(g_cfg.wpm));
    return;
  }
  if (strncmp(cmd, "IAMBIC:", 7) == 0) {
    const char c = static_cast<char>(toupper(static_cast<unsigned char>(cmd[7])));
    if (c == 'A')      g_cfg.iambic_mode = IambicVariant::ModeA;
    else if (c == 'B') g_cfg.iambic_mode = IambicVariant::ModeB;
    save_config_nvs();
    HOST_SERIAL.printf("OK:IAMBIC=%s\n", (g_cfg.iambic_mode == IambicVariant::ModeA) ? "A" : "B");
    return;
  }
  if (strncmp(cmd, "HID:", 4) == 0) {
    const char* arg = cmd + 4;
    if (strcmp(arg, "BRACKET") == 0 || strcmp(arg, "BRACKETS") == 0) {
      g_cfg.hid_map = HidKeyMap::Brackets;
    } else if (strcmp(arg, "CTRL") == 0) {
      g_cfg.hid_map = HidKeyMap::Ctrl;
    } else if (strcmp(arg, "OFF") == 0) {
      g_cfg.hid_map = HidKeyMap::Off;
    }
    // Release any active HID keys before switching scancode maps so nothing sticks.
    release_all_hid_keys();
    save_config_nvs();
    HOST_SERIAL.printf("OK:HID=%s\n", hid_map_name(g_cfg.hid_map));
    return;
  }
  if (strncmp(cmd, "PTT_HANG:", 9) == 0) {
    int val = atoi(cmd + 9);
    if (val < 0) val = 0;
    if (val > MAX_PTT_HANG_MS) val = MAX_PTT_HANG_MS;
    g_cfg.ptt_hang_ms = static_cast<uint16_t>(val);
    save_config_nvs();
    HOST_SERIAL.printf("OK:PTT_HANG=%u\n", static_cast<unsigned>(g_cfg.ptt_hang_ms));
    return;
  }
  if (strncmp(cmd, "TONE:", 5) == 0) {
    int val = atoi(cmd + 5);
    if (val < MIN_SIDETONE_HZ) val = MIN_SIDETONE_HZ;
    if (val > MAX_SIDETONE_HZ) val = MAX_SIDETONE_HZ;
    g_cfg.sidetone_hz = static_cast<uint16_t>(val);
    save_config_nvs();
    HOST_SERIAL.printf("OK:TONE=%u\n", static_cast<unsigned>(g_cfg.sidetone_hz));
    return;
  }
  if (strncmp(cmd, "SWAP:", 5) == 0) {
    g_cfg.paddle_swap = (cmd[5] == '1');
    save_config_nvs();
    HOST_SERIAL.printf("OK:SWAP=%d\n", g_cfg.paddle_swap ? 1 : 0);
    return;
  }
}

/**
 * @brief   Drains incoming USB CDC bytes, dispatching binary keying and ASCII frames.
 * @details Binary `0x01` (Key Down) and `0x02` (Key Up) call `apply_rig_outputs()`
 *          immediately inside the RX loop for sub-millisecond keying accuracy.
 *          To remain backwards-compatible with KiloCW's `\x01ID?\n` framed queries,
 *          if `0x01` arrives in the same USB packet immediately before an uppercase
 *          ASCII letter (`A`–`Z`), it is consumed as an SOH frame prefix instead of
 *          keying the transmitter.
 */
static void process_serial_input() {
  while (HOST_SERIAL.available() > 0) {
    const int raw = HOST_SERIAL.read();
    if (raw < 0) break;
    const uint8_t b = static_cast<uint8_t>(raw);

    // Emergency single-byte abort (CAN 0x18 / ESC 0x1B): drop rig immediately.
    if (b == CMD_BIN_ABORT_CAN || b == CMD_BIN_ABORT_ESC) {
      g_cmd_len = 0;
      emergency_key_up();
      continue;
    }

    // Binary 0x01: Key Down, unless peek() shows a legacy "\x01<ASCII_CMD>\n" packet.
    if (b == CMD_BIN_KEY_DOWN) {
      if (HOST_SERIAL.available() > 0) {
        const int next = HOST_SERIAL.peek();
        if (next >= 'A' && next <= 'Z') {
          g_cmd_len = 0;
          continue;  // Treat 0x01 as SOH framing prefix; do not key OK1.
        }
      }
      g_host_key_down = true;
      apply_rig_outputs();  // Actuate OK1/OK2 right away for sub-ms timing precision.
      continue;
    }

    // Binary 0x02: Key Up — release OK1 immediately and start the OK2 PTT hang tail.
    if (b == CMD_BIN_KEY_UP) {
      g_host_key_down = false;
      apply_rig_outputs();
      continue;
    }

    // End of ASCII control line: dispatch buffered command and reset line index.
    if (b == '\n' || b == '\r') {
      if (g_cmd_len > 0) {
        g_cmd_buf[g_cmd_len] = '\0';
        handle_text_command(g_cmd_buf);
        g_cmd_len = 0;
      }
      continue;
    }

    // Buffer printable ASCII characters while preventing buffer overrun on noise.
    if (b >= 0x20 && b <= 0x7E && (g_cmd_len + 1 < sizeof(g_cmd_buf))) {
      g_cmd_buf[g_cmd_len++] = static_cast<char>(b);
    }
  }
}

/** @} */  // end of serial_protocol

// ============================================================================
/**
 * @defgroup arduino_entry Arduino Lifecycle Entry Points
 * @brief    One-time hardware/USB bring-up (`setup`) and zero-blocking main loop (`loop`).
 * @{
 */
// ============================================================================

/**
 * @brief   Initializes safe GPIO states, NVS config, LEDC sidetone, and TinyUSB stack.
 * @details Pre-loads `LOW` onto `PIN_RIG_KEY` and `PIN_RIG_PTT` *before* switching them
 *          to `OUTPUT` mode so a connected transceiver never sees a spurious power-on
 *          key-down pulse. Seeds initial debounced toggle states from SW1/SW2 before
 *          starting TinyUSB so mute/mode switches are honored from millisecond zero.
 */
void setup() {
  // Pre-assert LOW before pinMode(OUTPUT) to eliminate boot-time TX glitches on J2.
  digitalWrite(PIN_RIG_KEY, LOW);
  pinMode(PIN_RIG_KEY, OUTPUT);

  digitalWrite(PIN_RIG_PTT, LOW);
  pinMode(PIN_RIG_PTT, OUTPUT);

  digitalWrite(PIN_STATUS_LED, LOW);
  pinMode(PIN_STATUS_LED, OUTPUT);

  // Enable internal pull-ups on switches and paddles (supplementing R3/R4 10k ext pull-ups).
  pinMode(PIN_MODE_SW, INPUT_PULLUP);
  pinMode(PIN_MUTE_SW, INPUT_PULLUP);
  pinMode(PIN_KEY_DIT, INPUT_PULLUP);
  pinMode(PIN_KEY_DAH, INPUT_PULLUP);

  // Read panel switches once at boot so SW1/SW2 states are valid before loop() starts.
  const uint32_t now_us = micros();
  g_in_mode_sw.raw_active = g_in_mode_sw.stable_active = (digitalRead(PIN_MODE_SW) == LOW);
  g_in_mute_sw.raw_active = g_in_mute_sw.stable_active = (digitalRead(PIN_MUTE_SW) == LOW);
  g_in_dit.last_change_us = g_in_dah.last_change_us = now_us;
  g_in_mode_sw.last_change_us = g_in_mute_sw.last_change_us = now_us;

  load_config_nvs();
  sidetone_init();

#if KILOKEYER_TINYUSB_COMPOSITE
  // Configure TinyUSB descriptors before USB.begin() so the host sees proper strings
  // and the <100 mA power budget on the very first enumeration packet.
  USB.productName(USB_PRODUCT_NAME);
  USB.manufacturerName(USB_MANUFACTURER_NAME);
  USB.usbPower(USB_MAX_POWER_MA);
  UsbSerial.begin(115200);
  UsbKeyboard.begin();
  USB.begin();
#else
  Serial.begin(115200);
#endif
}

/**
 * @brief   Non-blocking cooperative main loop servicing inputs, serial, keyer, and outputs.
 * @details Runs continuously at >50 kHz on ESP32-S3 with zero `delay()` calls so binary
 *          serial keying, 5 ms paddle debounce, Iambic A/B element timing, and the
 *          10-second stuck-key safety watchdog all execute with sub-millisecond jitter.
 */
void loop() {
  poll_hardware_inputs();
  process_serial_input();
  service_paddle_keyer();
  apply_rig_outputs();
}

/** @} */  // end of arduino_entry
