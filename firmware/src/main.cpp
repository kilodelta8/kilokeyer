/**
 * @file    main.cpp
 * @author  John Durham (KD8UFZ)
 * @brief   Multi-mode TinyUSB composite firmware for KiloKeyer Rev 1.0 THT Carrier PCB.
 * @details Core firmware for the header-mounted ESP32-S3-DevKitC-1 (U1) inside the
 *          KiloKeyer Rev 1.0 composite USB-C CW keyer and audio interface. Runs a
 *          zero-blocking cooperative main loop on native TinyUSB OTG (GPIO19/20 ->
 *          H5 -> internal FE1.1s hub Port 1) providing three concurrent capabilities:
 *          1. **KiloCW Serial Protocol (`USBCDC`):** Replies `KILOCW_KEYER_V1:HB1B` on
 *             identification queries, executes sub-millisecond binary `0x01` (Key Down)
 *             and `0x02` (Key Up) rig keying, and enforces a hard 10-second stuck-key
 *             safety watchdog to protect QRP transmitter finals.
 *          2. **USB HID Keyboard (`USBHIDKeyboard`):** Mirrors debounced Dit/Straight
 *             and Dah paddle closures to `[` / `]` or `LEFT_CTRL` / `RIGHT_CTRL` for
 *             VBand, Vail, and MorseChat without blocking isolated transceiver keying.
 *          3. **3-Mode Standalone Hardware Keyer Engine:** A momentary tactile button
 *             on SW1 (`GPIO4`, 40 ms debounce) cycles `Straight -> Iambic Mode A ->
 *             Iambic Mode B`, saves the selection to ESP32 NVS (`Preferences`), blinks
 *             LED1 (`GPIO15`, 1x/2x/3x), and plays non-blocking local piezo Morse
 *             confirmation (`S`/`A`/`B` on LS1 `GPIO14` when SW2 `GPIO5` is unmuted).
 *
 * @note    All timing uses wrap-safe unsigned subtraction on `micros()` and `millis()`,
 *          so the keyer runs indefinitely past 32-bit timer rollovers with zero glitches.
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
 * @details Enabled when `ARDUINO_USB_MODE=0` (USB-OTG TinyUSB mode) so the ESP32-S3
 *          enumerates simultaneously as USB CDC Serial and a USB HID Keyboard.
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
 * @brief   Selects which USB HID keyboard scancodes mirror Dit and Dah paddles.
 * @details Allows practice on VBand, Vail, and browser CW sites without re-flashing;
 *          selectable live over USB CDC (`HID:BRACKET|CTRL|OFF`).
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
  KeyerMode keyer_mode  = DEFAULT_KEYER_MODE;   ///< Active mode: Straight, Iambic A, or Iambic B.
  uint8_t   wpm         = DEFAULT_WPM;          ///< Standalone speed in WPM (5..60).
  HidKeyMap hid_map     = HidKeyMap::Brackets;  ///< USB HID paddle keycode mapping.
  uint16_t  ptt_hang_ms = DEFAULT_PTT_HANG_MS;  ///< OK2 PTT hold tail after key-up (ms).
  uint16_t  sidetone_hz = DEFAULT_SIDETONE_HZ;  ///< LS1 LEDC PWM sidetone frequency (Hz).
  bool      paddle_swap = false;                ///< false: Tip=Dit/Ring=Dah; true: swapped.
};

/**
 * @brief   Per-pin software debounce tracker for active-LOW paddles, button, and mute switch.
 * @details Tracks both the instantaneous raw sample and the last-accepted stable state
 *          against a microsecond timestamp so contact chatter cannot leak into timing.
 */
struct DebouncedInput {
  int      pin;             ///< ESP32-S3 GPIO number configured with INPUT_PULLUP.
  bool     raw_active;      ///< Instantaneous sampled state (true when pin reads LOW).
  bool     stable_active;   ///< Debounced state exposed to the keyer and UI handlers.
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

/**
 * @brief   Non-blocking local piezo Morse feedback state for mode-change confirmation.
 * @details Plays `'S'` (`...`), `'A'` (`.-`), or `'B'` (`-...`) strictly on LS1 (never
 *          keying OK1/OK2) whenever SW1 cycles modes so you can confirm mode by ear in
 *          the dark or in the field.
 */
struct ModeAudioFeedback {
  const char* pattern;     ///< Current Morse pattern string (e.g. `"..."`), or nullptr if idle.
  uint8_t     elem_idx;    ///< Index of the current dot/dash character inside `pattern`.
  bool        tone_on;     ///< True during element tone-on phase; false during inter-element gap.
  uint32_t    deadline_ms; ///< `millis()` timestamp for the next tone/gap transition.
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
static DebouncedInput g_in_dit      = {PIN_KEY_DIT, false, false, 0};
/** @brief Debounced Dah paddle input (GPIO7, J1 Ring). */
static DebouncedInput g_in_dah      = {PIN_KEY_DAH, false, false, 0};
/** @brief Debounced SW1 Momentary Mode Button input (GPIO4, active-LOW, 40 ms debounce). */
static DebouncedInput g_in_mode_btn = {PIN_MODE_BTN, false, false, 0};
/** @brief Debounced SW2 Sidetone Mute Toggle input (GPIO5: LOW=Active, HIGH=Muted). */
static DebouncedInput g_in_mute_sw  = {PIN_MUTE_SW, false, false, 0};

/** @brief Previous debounced state of SW1 used for clean press-edge detection. */
static bool g_prev_mode_btn_active = false;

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

// Non-blocking LED1 mode-blink tracker (1x Straight, 2x Iambic A, 3x Iambic B).
static uint8_t  g_led_blinks_left  = 0;      ///< Remaining blink cycles to display on LED1.
static bool     g_led_blink_on     = false;  ///< Current phase of an active mode blink.
static uint32_t g_led_blink_next   = 0;      ///< `millis()` deadline for next LED1 blink toggle.

/** @brief Non-blocking local piezo Morse confirmation player (`S`, `A`, or `B`). */
static ModeAudioFeedback g_mode_fb = {nullptr, 0, false, 0};

static KeyerState g_keyer_state    = KeyerState::Idle;  ///< Current Iambic FSM state.
static uint32_t   g_keyer_deadline = 0;                 ///< `micros()` end time of current element/gap.
static bool       g_dit_latched    = false;             ///< Squeeze memory: dit queued during dah.
static bool       g_dah_latched    = false;             ///< Squeeze memory: dah queued during dit.
static bool       g_last_was_dit   = false;             ///< Tracks last element for squeeze alternation.

// Shadow state for USB HID keys prevents flooding the host with duplicate HID reports.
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
 * @details Uses standard PARIS timing (`1200000 / WPM` microseconds per dit) and clamps
 *          WPM to `[MIN_WPM, MAX_WPM]` defensively against corrupted NVS values.
 * @return  Duration of one dit element in microseconds.
 */
static inline uint32_t dit_duration_us() {
  const uint32_t wpm = (g_cfg.wpm < MIN_WPM) ? MIN_WPM
                     : ((g_cfg.wpm > MAX_WPM) ? MAX_WPM : g_cfg.wpm);
  return 1200000UL / wpm;
}

/**
 * @brief   Converts a `KeyerMode` enum value to its protocol/status string token.
 * @param[in] mode  Active `KeyerMode` enum value.
 * @return  Null-terminated static string (`"STRAIGHT"`, `"IAMBIC_A"`, or `"IAMBIC_B"`).
 */
static const char* keyer_mode_name(KeyerMode mode) {
  switch (mode) {
    case MODE_STRAIGHT: return "STRAIGHT";
    case MODE_IAMBIC_A: return "IAMBIC_A";
    case MODE_IAMBIC_B: return "IAMBIC_B";
  }
  return "IAMBIC_B";
}

/**
 * @brief   Persists the active `g_cfg` settings into ESP32-S3 NVS flash.
 * @details Called only on explicit mode-button presses or serial config updates so
 *          internal flash wear remains negligible over years of operation.
 */
static void save_config_nvs() {
  g_prefs.begin(NVS_NAMESPACE, false);
  g_prefs.putUChar("mode",      static_cast<uint8_t>(g_cfg.keyer_mode));
  g_prefs.putUChar("wpm",       g_cfg.wpm);
  g_prefs.putUChar("hid_map",   static_cast<uint8_t>(g_cfg.hid_map));
  g_prefs.putUShort("ptt_hang", g_cfg.ptt_hang_ms);
  g_prefs.putUShort("tone_hz",  g_cfg.sidetone_hz);
  g_prefs.putBool("swap",       g_cfg.paddle_swap);
  g_prefs.end();
}

/**
 * @brief   Loads saved keyer settings from ESP32-S3 NVS flash at boot.
 * @details Falls back to Rev 1.0 defaults (`MODE_IAMBIC_B`, `18 WPM`, `Brackets`,
 *          `250 ms` PTT hang, `650 Hz` sidetone) on a blank chip and range-checks
 *          every field before exposing it to the keyer state machine.
 */
static void load_config_nvs() {
  g_prefs.begin(NVS_NAMESPACE, true);
  const uint8_t mode_u = g_prefs.getUChar("mode", static_cast<uint8_t>(DEFAULT_KEYER_MODE));
  g_cfg.wpm            = g_prefs.getUChar("wpm", DEFAULT_WPM);
  const uint8_t hid_u  = g_prefs.getUChar("hid_map", static_cast<uint8_t>(HidKeyMap::Brackets));
  g_cfg.ptt_hang_ms    = g_prefs.getUShort("ptt_hang", DEFAULT_PTT_HANG_MS);
  g_cfg.sidetone_hz    = g_prefs.getUShort("tone_hz", DEFAULT_SIDETONE_HZ);
  g_cfg.paddle_swap    = g_prefs.getBool("swap", false);
  g_prefs.end();

  // Sanity-clamp all loaded fields in case NVS was partially erased or migrated.
  if (mode_u <= static_cast<uint8_t>(MODE_IAMBIC_B)) {
    g_cfg.keyer_mode = static_cast<KeyerMode>(mode_u);
  }
  if (g_cfg.wpm < MIN_WPM || g_cfg.wpm > MAX_WPM) g_cfg.wpm = DEFAULT_WPM;
  if (hid_u <= static_cast<uint8_t>(HidKeyMap::Off)) {
    g_cfg.hid_map = static_cast<HidKeyMap>(hid_u);
  }
  if (g_cfg.ptt_hang_ms > MAX_PTT_HANG_MS) g_cfg.ptt_hang_ms = DEFAULT_PTT_HANG_MS;
  if (g_cfg.sidetone_hz < MIN_SIDETONE_HZ || g_cfg.sidetone_hz > MAX_SIDETONE_HZ) {
    g_cfg.sidetone_hz = DEFAULT_SIDETONE_HZ;
  }
}

/** @} */  // end of timing_nvs

// ============================================================================
/**
 * @defgroup hardware_actuators Hardware Actuators, Mode Feedback, HID & Watchdog
 * @brief    LEDC PWM piezo sidetone, non-blocking LED1/LS1 mode feedback, USB HID
 *           keyboard emitter, isolated OK1/OK2 optocouplers, and 10s safety watchdog.
 * @{
 */
// ============================================================================

/**
 * @brief   Configures ESP32-S3 LEDC hardware PWM on `PIN_SIDETONE` (GPIO14).
 * @details Starts at 0% duty so the piezo stays quiet at power-on. Supports both
 *          Arduino-ESP32 v2.x and v3.x LEDC APIs via compile-time version guards.
 */
static void sidetone_init() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcAttach(PIN_SIDETONE, g_cfg.sidetone_hz, SIDETONE_LEDC_RES_BIT);
  ledcWrite(PIN_SIDETONE, 0);
#else
  ledcSetup(SIDETONE_LEDC_CHANNEL, g_cfg.sidetone_hz, SIDETONE_LEDC_RES_BIT);
  ledcAttachPin(PIN_SIDETONE, SIDETONE_LEDC_CHANNEL);
  ledcWrite(SIDETONE_LEDC_CHANNEL, 0);
#endif
}

/**
 * @brief   Starts or silences the local piezo sidetone on LS1, gated by SW2.
 * @details Hardware toggle SW2 (`PIN_MUTE_SW`, GPIO5) is active-LOW when unmuted.
 *          Skips redundant LEDC writes when state hasn't changed to prevent phase clicks.
 * @param[in] want_tone  True when keying OR non-blocking mode feedback requests audio.
 */
static void set_sidetone_output(bool want_tone) {
  const bool unmuted = g_in_mute_sw.stable_active;  // LOW on GPIO5 == Sidetone Active.
  const bool want_on = want_tone && unmuted;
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
    ledcWriteTone(SIDETONE_LEDC_CHANNEL, g_cfg.sidetone_hz);
  } else {
    ledcWrite(SIDETONE_LEDC_CHANNEL, 0);
  }
#endif
}

/**
 * @brief   Cancels any in-progress local Morse mode chime immediately.
 * @details Called whenever real host or paddle keying starts so live CW always takes
 *          priority over mode-confirmation audio on LS1.
 */
static void cancel_mode_audio_feedback() {
  g_mode_fb.pattern  = nullptr;
  g_mode_fb.elem_idx = 0;
  g_mode_fb.tone_on  = false;
}

/**
 * @brief   Triggers non-blocking LED1 blinks (1x/2x/3x) and piezo Morse 'S'/'A'/'B'.
 * @details Gives immediate tactile/audible confirmation when SW1 cycles modes without
 *          ever keying OK1/OK2 or blocking `loop()`.
 * @param[in] mode          Newly selected `KeyerMode` (Straight, Iambic A, or Iambic B).
 * @param[in] play_sidetone True to sound Morse `'S'`/`'A'`/`'B'` on LS1 (if SW2 unmuted).
 */
static void trigger_mode_feedback(KeyerMode mode, bool play_sidetone) {
  const uint32_t now_ms = millis();

  // Blink count: 1 = Straight, 2 = Iambic A, 3 = Iambic B.
  g_led_blinks_left = static_cast<uint8_t>(mode) + 1;
  g_led_blink_on    = true;
  g_led_blink_next  = now_ms + MODE_LED_BLINK_MS;
  digitalWrite(PIN_STATUS_LED, HIGH);

  if (!play_sidetone) {
    cancel_mode_audio_feedback();
    return;
  }

  // Queue local-only Morse confirmation character on LS1 (never touches OK1/OK2).
  switch (mode) {
    case MODE_STRAIGHT: g_mode_fb.pattern = "...";  break;  // 'S' (Straight)
    case MODE_IAMBIC_A: g_mode_fb.pattern = ".-";   break;  // 'A' (Iambic Mode A)
    case MODE_IAMBIC_B: g_mode_fb.pattern = "-..."; break;  // 'B' (Iambic Mode B)
  }
  g_mode_fb.elem_idx    = 0;
  g_mode_fb.tone_on     = true;
  const uint32_t dur_ms = (g_mode_fb.pattern[0] == '-') ? (3UL * MODE_TONE_DIT_MS) : MODE_TONE_DIT_MS;
  g_mode_fb.deadline_ms = now_ms + dur_ms;
}

/**
 * @brief   Advances non-blocking LED1 mode blinks and local piezo 'S'/'A'/'B' feedback.
 * @details Runs every `loop()` tick using wrap-safe `millis()` comparisons.
 */
static void service_mode_feedback() {
  const uint32_t now_ms = millis();

  // Step 1: Service LED1 1x/2x/3x blink sequence.
  if (g_led_blinks_left > 0 && static_cast<int32_t>(now_ms - g_led_blink_next) >= 0) {
    if (g_led_blink_on) {
      g_led_blink_on = false;
      digitalWrite(PIN_STATUS_LED, LOW);
      --g_led_blinks_left;
      g_led_blink_next = now_ms + MODE_LED_BLINK_MS;
    } else {
      g_led_blink_on = true;
      digitalWrite(PIN_STATUS_LED, HIGH);
      g_led_blink_next = now_ms + MODE_LED_BLINK_MS;
    }
  }

  // Step 2: Service local piezo Morse letter ('S', 'A', or 'B') on LS1.
  if (g_mode_fb.pattern != nullptr && static_cast<int32_t>(now_ms - g_mode_fb.deadline_ms) >= 0) {
    if (g_mode_fb.tone_on) {
      g_mode_fb.tone_on = false;
      ++g_mode_fb.elem_idx;
      if (g_mode_fb.pattern[g_mode_fb.elem_idx] == '\0') {
        cancel_mode_audio_feedback();
      } else {
        g_mode_fb.deadline_ms = now_ms + MODE_TONE_DIT_MS;  // 1-dit inter-element space.
      }
    } else {
      g_mode_fb.tone_on     = true;
      const bool is_dah     = (g_mode_fb.pattern[g_mode_fb.elem_idx] == '-');
      g_mode_fb.deadline_ms = now_ms + (is_dah ? (3UL * MODE_TONE_DIT_MS) : MODE_TONE_DIT_MS);
    }
  }
}

/**
 * @brief   Releases any held USB HID keyboard keys and clears local shadow flags.
 * @details Called on emergency abort, watchdog trip, or HID map switches so a key
 *          can never stay stuck down on the host OS.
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
 * @details Runs in parallel with the standalone rig keyer so VBand, Vail, and
 *          MorseChat receive raw paddle presses without blocking OK1/OK2 keying.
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
  g_led_blinks_left = 0;
  cancel_mode_audio_feedback();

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
 *          after key-up, and enforces the hard 10-second (`STUCK_KEY_WATCHDOG_MS`) cutoff.
 * @warning Once the 10-second watchdog trips, keying stays locked out until both serial
 *          and physical paddle inputs return to idle.
 */
static void apply_rig_outputs() {
  const uint32_t now_ms = millis();
  const bool requested  = g_host_key_down || g_paddle_key_down;

  // Stay latched safe after a watchdog trip until the fault condition clears.
  if (g_watchdog_tripped) {
    if (!requested) {
      g_watchdog_tripped = false;
    }
    return;
  }

  if (requested) {
    // Live keying always pre-empts any in-progress local mode-confirmation chime.
    if (g_mode_fb.pattern != nullptr) {
      cancel_mode_audio_feedback();
    }

    if (!g_rig_key_active) {
      // Pull GPIO11 HIGH first (~9.5 mA into OK2 LED) so rig PTT settles ahead of RF key.
      if (!g_rig_ptt_active) {
        g_rig_ptt_active = true;
        digitalWrite(PIN_RIG_PTT, HIGH);
      }
      // Pull GPIO10 HIGH (~9.5 mA into OK1 LED) to close isolated J2 Tip-to-Sleeve.
      g_rig_key_active = true;
      g_key_down_since = now_ms;
      digitalWrite(PIN_RIG_KEY, HIGH);
      if (g_led_blinks_left == 0) {
        digitalWrite(PIN_STATUS_LED, HIGH);
      }
    }
    set_sidetone_output(true);

    // Hard 10-second stuck-key safety guard: protect QRP PA finals if host hangs.
    if ((now_ms - g_key_down_since) >= STUCK_KEY_WATCHDOG_MS) {
      emergency_key_up();
      g_watchdog_tripped = true;
      HOST_SERIAL.print("ERR:WATCHDOG_KEY_UP\n");
    }
  } else {
    if (g_rig_key_active) {
      g_rig_key_active = false;
      digitalWrite(PIN_RIG_KEY, LOW);
      if (g_led_blinks_left == 0) {
        digitalWrite(PIN_STATUS_LED, LOW);
      }
      g_ptt_release_at = now_ms + g_cfg.ptt_hang_ms;
    }

    // Drive LS1 only if a non-blocking mode-change chime ('S'/'A'/'B') is active.
    set_sidetone_output(g_mode_fb.pattern != nullptr && g_mode_fb.tone_on);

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
 * @defgroup paddle_engine Debounced Inputs, Mode Button & Standalone Keyer Engine
 * @brief    Software debounce, momentary SW1 mode cycling, and Straight / Iambic A /
 *           Iambic B element generation driven by J1 paddles.
 * @{
 */
// ============================================================================

/**
 * @brief   Updates one active-LOW debounced GPIO channel using a stability timer.
 * @param[in,out] in         Reference to the `DebouncedInput` struct to update.
 * @param[in]     now_us     Current `micros()` timestamp in microseconds.
 * @param[in]     window_us  Required stability window in microseconds.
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
 * @brief   Samples and debounces paddles (5 ms), SW1 mode button (40 ms), and SW2 (20 ms).
 */
static void poll_hardware_inputs() {
  const uint32_t now_us = micros();
  update_debounced_input(g_in_dit,      now_us, DEBOUNCE_US);
  update_debounced_input(g_in_dah,      now_us, DEBOUNCE_US);
  update_debounced_input(g_in_mode_btn, now_us, MODE_BTN_DEBOUNCE_MS * 1000UL);
  update_debounced_input(g_in_mute_sw,  now_us, SWITCH_DEBOUNCE_MS * 1000UL);
}

/**
 * @brief   Applies a new standalone `KeyerMode`, saves it to NVS, and triggers feedback.
 * @details Resets any active Iambic squeeze state so switching modes cleanly drops
 *          in-flight latches without sticking the output.
 * @param[in] new_mode       Target mode (`MODE_STRAIGHT`, `MODE_IAMBIC_A`, `MODE_IAMBIC_B`).
 * @param[in] persist        True to commit the new mode to ESP32-S3 NVS flash.
 * @param[in] play_sidetone  True to sound Morse `'S'`/`'A'`/`'B'` on LS1 (if SW2 unmuted).
 */
static void set_keyer_mode(KeyerMode new_mode, bool persist, bool play_sidetone) {
  g_cfg.keyer_mode  = new_mode;
  g_keyer_state     = KeyerState::Idle;
  g_dit_latched     = false;
  g_dah_latched     = false;
  g_paddle_key_down = false;

  if (persist) {
    save_config_nvs();
  }
  trigger_mode_feedback(new_mode, play_sidetone);
}

/**
 * @brief   Detects short presses on momentary pushbutton SW1 (GPIO4) to cycle modes.
 * @details Triggers once on the debounced falling edge (inactive -> active-LOW),
 *          stepping `Straight -> Iambic A -> Iambic B -> Straight` and emitting a
 *          status line on USB CDC so host monitors stay informed.
 */
static void service_mode_button() {
  const bool active = g_in_mode_btn.stable_active;
  if (active && !g_prev_mode_btn_active) {
    const uint8_t next_u = (static_cast<uint8_t>(g_cfg.keyer_mode) + 1U) % 3U;
    set_keyer_mode(static_cast<KeyerMode>(next_u), true, true);
    HOST_SERIAL.printf("MODE:%s\n", keyer_mode_name(g_cfg.keyer_mode));
  }
  g_prev_mode_btn_active = active;
}

/**
 * @brief   Advances the standalone 3-mode (Straight / Iambic A / Iambic B) keyer engine.
 * @details Applies optional Dit/Dah swap, mirrors raw paddle closures to USB HID
 *          without blocking rig keying, and executes either straight-key pass-through
 *          or microsecond-timed Iambic Mode A / Mode B squeeze logic.
 * @note    Must be called continuously from `loop()` with zero `delay()` calls.
 */
static void service_paddle_keyer() {
  const bool dit_in = g_cfg.paddle_swap ? g_in_dah.stable_active : g_in_dit.stable_active;
  const bool dah_in = g_cfg.paddle_swap ? g_in_dit.stable_active : g_in_dah.stable_active;

  // Always update USB HID paddles in parallel so web keyers work alongside the rig.
  update_hid_paddles(dit_in, dah_in);

  // Mode 0: Straight Key — either J1 Tip or Ring keys directly (supports TS or TRS plugs).
  if (g_cfg.keyer_mode == MODE_STRAIGHT) {
    g_keyer_state     = KeyerState::Idle;
    g_dit_latched     = false;
    g_dah_latched     = false;
    g_paddle_key_down = dit_in || dah_in;
    return;
  }

  // Mode 1 (Iambic A) and Mode 2 (Iambic B) microsecond state machine.
  const uint32_t now_us = micros();
  const uint32_t dit_us = dit_duration_us();

  // Latch opposite paddle during an active element to capture iambic squeeze memory.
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
      // Signed delta keeps deadline checks immune to 32-bit micros() rollover.
      if (static_cast<int32_t>(now_us - g_keyer_deadline) < 0) return;

      g_paddle_key_down = false;

      // Mode A vs. Mode B squeeze-completion distinction:
      // - Mode A drops squeeze latches when both paddles are released, finishing only
      //   the current element.
      // - Mode B retains the latched opposite element so one extra alternate element
      //   fires immediately after the inter-element gap.
      if (g_cfg.keyer_mode == MODE_IAMBIC_A && !dit_in && !dah_in) {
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
 *           ASCII configuration/handshake commands (`ID?`, `MODE:`, `WPM:`, `HID:`).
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
 *          `MODE:<STRAIGHT|IAMBIC_A|IAMBIC_B>`, `IAMBIC:<A|B>`, `WPM:<5-60>`,
 *          `HID:<BRACKET|CTRL|OFF>`, `PTT_HANG:<0-2000>`, `TONE:<300-1200>`, and
 *          `SWAP:<0|1>`.
 * @param[in] cmd  Null-terminated ASCII command string (CR/LF already stripped).
 */
static void handle_text_command(const char* cmd) {
  if (cmd[0] == '\0') return;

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
        "STATUS:ID=%s;MODE=%s;WPM=%u;HID=%s;PTT_HANG=%u;TONE=%u;MUTE=%d;SWAP=%d\n",
        KILOCW_USB_ID_STRING,
        keyer_mode_name(g_cfg.keyer_mode),
        static_cast<unsigned>(g_cfg.wpm),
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
  if (strncmp(cmd, "MODE:", 5) == 0) {
    const char* arg = cmd + 5;
    if (strcmp(arg, "STRAIGHT") == 0 || strcmp(arg, "0") == 0) {
      set_keyer_mode(MODE_STRAIGHT, true, true);
    } else if (strcmp(arg, "IAMBIC_A") == 0 || strcmp(arg, "A") == 0 || strcmp(arg, "1") == 0) {
      set_keyer_mode(MODE_IAMBIC_A, true, true);
    } else if (strcmp(arg, "IAMBIC_B") == 0 || strcmp(arg, "B") == 0 || strcmp(arg, "2") == 0) {
      set_keyer_mode(MODE_IAMBIC_B, true, true);
    }
    HOST_SERIAL.printf("OK:MODE=%s\n", keyer_mode_name(g_cfg.keyer_mode));
    return;
  }
  if (strncmp(cmd, "IAMBIC:", 7) == 0) {
    const char c = static_cast<char>(toupper(static_cast<unsigned char>(cmd[7])));
    if (c == 'A')      set_keyer_mode(MODE_IAMBIC_A, true, true);
    else if (c == 'B') set_keyer_mode(MODE_IAMBIC_B, true, true);
    HOST_SERIAL.printf("OK:MODE=%s\n", keyer_mode_name(g_cfg.keyer_mode));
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
  if (strncmp(cmd, "HID:", 4) == 0) {
    const char* arg = cmd + 4;
    if (strcmp(arg, "BRACKET") == 0 || strcmp(arg, "BRACKETS") == 0) {
      g_cfg.hid_map = HidKeyMap::Brackets;
    } else if (strcmp(arg, "CTRL") == 0) {
      g_cfg.hid_map = HidKeyMap::Ctrl;
    } else if (strcmp(arg, "OFF") == 0) {
      g_cfg.hid_map = HidKeyMap::Off;
    }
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
 * @details Binary `0x01` (Key Down) and `0x02` (Key Up) actuate OK1/OK2 immediately
 *          for sub-millisecond keying precision. Legacy `\x01ID?\n` framed queries are
 *          auto-detected via `peek()` when an uppercase ASCII letter immediately follows
 *          `0x01` in the same USB packet.
 */
static void process_serial_input() {
  while (HOST_SERIAL.available() > 0) {
    const int raw = HOST_SERIAL.read();
    if (raw < 0) break;
    const uint8_t b = static_cast<uint8_t>(raw);

    if (b == CMD_BIN_ABORT_CAN || b == CMD_BIN_ABORT_ESC) {
      g_cmd_len = 0;
      emergency_key_up();
      continue;
    }

    if (b == CMD_BIN_KEY_DOWN) {
      if (HOST_SERIAL.available() > 0) {
        const int next = HOST_SERIAL.peek();
        if (next >= 'A' && next <= 'Z') {
          g_cmd_len = 0;
          continue;  // Consume legacy SOH frame prefix without keying OK1.
        }
      }
      g_host_key_down = true;
      apply_rig_outputs();
      continue;
    }

    if (b == CMD_BIN_KEY_UP) {
      g_host_key_down = false;
      apply_rig_outputs();
      continue;
    }

    if (b == '\n' || b == '\r') {
      if (g_cmd_len > 0) {
        g_cmd_buf[g_cmd_len] = '\0';
        handle_text_command(g_cmd_buf);
        g_cmd_len = 0;
      }
      continue;
    }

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
 * @details Pre-loads `LOW` onto `PIN_RIG_KEY` and `PIN_RIG_PTT` before setting `OUTPUT`
 *          mode to eliminate power-on key-down glitches. Blinks LED1 (1x/2x/3x) on boot
 *          to visually indicate the saved `KeyerMode` loaded from NVS.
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
  pinMode(PIN_MODE_BTN, INPUT_PULLUP);
  pinMode(PIN_MUTE_SW,  INPUT_PULLUP);
  pinMode(PIN_KEY_DIT,  INPUT_PULLUP);
  pinMode(PIN_KEY_DAH,  INPUT_PULLUP);

  // Seed initial debounced switch states so a held button at boot doesn't falsely cycle.
  const uint32_t now_us = micros();
  g_in_mode_btn.raw_active = g_in_mode_btn.stable_active = (digitalRead(PIN_MODE_BTN) == LOW);
  g_prev_mode_btn_active   = g_in_mode_btn.stable_active;
  g_in_mute_sw.raw_active  = g_in_mute_sw.stable_active  = (digitalRead(PIN_MUTE_SW) == LOW);
  g_in_dit.last_change_us  = g_in_dah.last_change_us     = now_us;
  g_in_mode_btn.last_change_us = g_in_mute_sw.last_change_us = now_us;

  load_config_nvs();
  sidetone_init();

#if KILOKEYER_TINYUSB_COMPOSITE
  USB.productName(USB_PRODUCT_NAME);
  USB.manufacturerName(USB_MANUFACTURER_NAME);
  USB.usbPower(USB_MAX_POWER_MA);
  UsbSerial.begin(115200);
  UsbKeyboard.begin();
  USB.begin();
#else
  Serial.begin(115200);
#endif

  // Visually blink saved mode on LED1 at boot (1x Straight, 2x Iambic A, 3x Iambic B)
  // without playing audio so plugging in at night stays quiet.
  trigger_mode_feedback(g_cfg.keyer_mode, false);
}

/**
 * @brief   Non-blocking cooperative main loop servicing inputs, mode UI, serial, and outputs.
 */
void loop() {
  poll_hardware_inputs();
  service_mode_button();
  service_mode_feedback();
  process_serial_input();
  service_paddle_keyer();
  apply_rig_outputs();
}

/** @} */  // end of arduino_entry
