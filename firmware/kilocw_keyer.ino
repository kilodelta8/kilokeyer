/**
 * @file    kilocw_keyer.ino
 * @author  John Durham (KD8UFZ)
 * @brief   Arduino IDE compatibility shim for KiloKeyer Rev 1.0 ESP32-S3 firmware.
 * @details Delegates directly to the canonical PlatformIO source in `src/main.cpp` so
 *          builders using either PlatformIO or the Arduino IDE compile the exact same
 *          firmware with zero copy-paste drift.
 *
 *          Required Arduino IDE Board Settings (ESP32-S3-DevKitC-1):
 *          - **Board:** ESP32S3 Dev Module
 *          - **USB Mode:** USB-OTG (TinyUSB) — sets `ARDUINO_USB_MODE=0`
 *          - **USB CDC On Boot:** Enabled — sets `ARDUINO_USB_CDC_ON_BOOT=1`
 *
 * @note    PlatformIO ignores this `.ino` file because its `src_dir` defaults to
 *          `firmware/src/`, so keeping this shim here causes zero duplicate-symbol errors.
 * @license SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "src/main.cpp"
