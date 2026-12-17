#!/usr/bin/env bash
##
# @file    flash-keyer.sh
# @author  John Durham (KD8UFZ)
# @brief   Cross-platform (macOS / Ubuntu Linux) ESP32-S3 flasher for KiloKeyer Rev 1.0.
# @details Auto-detects the ESP32-S3-DevKitC-1 native USB OTG serial port
#          (/dev/cu.usbmodem* on macOS, /dev/ttyACM* on Ubuntu Linux) and flashes
#          KiloKeyer firmware via either PlatformIO (--pio, default) or esptool.py
#          (--esptool <file.bin>). Deliberately avoids any llvm/clang dependencies.
# @license SPDX-License-Identifier: GPL-3.0-or-later
##

# Fail fast on any command error (-e), unset variable (-u), or broken pipeline (-o pipefail)
# so we never silently flash the wrong port or continue past a failed build.
set -euo pipefail

# Resolve repository root relative to this script's physical location so builders can
# invoke ./scripts/flash-keyer.sh from any working directory.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
FIRMWARE_DIR="${REPO_ROOT}/firmware"

# Default runtime options (overridable via CLI flags below).
MODE="pio"          # Default to PlatformIO full build + upload
PORT=""             # Empty triggers OS-specific auto-detection
BIN_PATH=""         # Required only when MODE="esptool"
OPEN_MONITOR=0      # Set to 1 by --monitor to open 115200 8N1 console post-flash
BAUD="460800"       # Reliable high-speed flash baud on ESP32-S3 native USB CDC

##
# @brief Prints CLI usage instructions and supported options to stdout.
##
usage() {
    cat <<EOF
KiloKeyer Rev 1.0 ESP32-S3 Flasher — John Durham (KD8UFZ)

Usage:
  ./scripts/flash-keyer.sh [options]

Options:
  --pio                  Build and flash via PlatformIO (default)
  --esptool <file.bin>   Flash a pre-built .bin image via esptool.py
  --port <device>        Manually specify serial port (overrides auto-detect)
  --baud <rate>          Flash baud rate for esptool (default: 460800)
  --monitor              Open 115200 8N1 serial monitor after flashing
  -h, --help             Show this help message
EOF
}

##
# @brief   Auto-detects the first likely ESP32-S3 USB serial device node.
# @details Checks native USB OTG CDC device names first (usbmodem on macOS, ttyACM on
#          Linux) because KiloKeyer Rev 1.0 wires U1's native OTG (GPIO19/20) to the
#          internal FE1.1s hub. Falls back to external UART bridge names (usbserial /
#          ttyUSB) in case the builder is flashing via the DevKitC-1's secondary UART port.
# @return  Prints the detected device path to stdout and returns 0, or returns 1 if none found.
##
detect_port() {
    local os_name
    os_name="$(uname -s)"

    if [[ "${os_name}" == "Darwin" ]]; then
        # macOS callout devices (/dev/cu.*) do not block waiting for DCD like /dev/tty.*,
        # which is essential for reliable esptool/PlatformIO DTR/RTS reset handshakes.
        for candidate in /dev/cu.usbmodem* /dev/cu.usbserial*; do
            if [[ -e "${candidate}" ]]; then
                echo "${candidate}"
                return 0
            fi
        done
    else
        # Ubuntu / Linux: ESP32-S3 native TinyUSB CDC binds to cdc_acm (/dev/ttyACM*),
        # while CP210x/CH340 UART bridge ports bind to /dev/ttyUSB*.
        for candidate in /dev/ttyACM* /dev/ttyUSB*; do
            if [[ -e "${candidate}" ]]; then
                echo "${candidate}"
                return 0
            fi
        done
    fi

    return 1
}

# Parse command-line flags; reject unknown arguments early with usage help.
while [[ $# -gt 0 ]]; do
    case "$1" in
        --pio)
            MODE="pio"
            shift
            ;;
        --esptool)
            MODE="esptool"
            BIN_PATH="${2:-}"
            # Guard against missing filename argument before shifting 2 positions.
            if [[ -z "${BIN_PATH}" ]]; then
                echo "Error: --esptool requires a path to a .bin firmware image." >&2
                exit 1
            fi
            shift 2
            ;;
        --port)
            PORT="${2:-}"
            if [[ -z "${PORT}" ]]; then
                echo "Error: --port requires a serial device path." >&2
                exit 1
            fi
            shift 2
            ;;
        --baud)
            BAUD="${2:-460800}"
            shift 2
            ;;
        --monitor)
            OPEN_MONITOR=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage
            exit 1
            ;;
    esac
done

# Auto-detect the ESP32-S3 port when --port was not explicitly supplied.
if [[ -z "${PORT}" ]]; then
    if ! PORT="$(detect_port)"; then
        echo "Error: No ESP32-S3 USB serial port detected." >&2
        echo "Tip: Use a data-capable USB-C cable, or hold BOOT while tapping RESET." >&2
        exit 1
    fi
fi

echo "==> Target Port: ${PORT}"
echo "==> Flash Mode:  ${MODE}"

# On Ubuntu/Linux, non-root users must belong to the 'dialout' group to open /dev/ttyACM*.
# Catching this upfront gives a clear fix instead of a cryptic Python PermissionError.
if [[ "$(uname -s)" == "Linux" && ! -w "${PORT}" ]]; then
    echo "Error: No write permission on ${PORT}." >&2
    echo "Run: sudo usermod -aG dialout \$USER  (then log out and back in)." >&2
    exit 1
fi

if [[ "${MODE}" == "pio" ]]; then
    # Verify PlatformIO Core and the firmware project file before invoking a build.
    if ! command -v pio >/dev/null 2>&1; then
        echo "Error: PlatformIO ('pio') not found in PATH." >&2
        echo "Install PlatformIO Core via pipx/pip3 (no llvm/clang needed)." >&2
        exit 1
    fi
    if [[ ! -f "${FIRMWARE_DIR}/platformio.ini" ]]; then
        echo "Error: ${FIRMWARE_DIR}/platformio.ini not found." >&2
        exit 1
    fi

    echo "==> Building and flashing KiloKeyer Rev 1.0 via PlatformIO..."
    pio run -d "${FIRMWARE_DIR}" -t upload --upload-port "${PORT}"

    # Optional post-flash console at 115200 8N1 for verifying ID? / STATUS? handshakes.
    if [[ "${OPEN_MONITOR}" -eq 1 ]]; then
        pio device monitor -d "${FIRMWARE_DIR}" -p "${PORT}" -b 115200
    fi
else
    # Pre-built binary mode: verify the target .bin exists before touching the chip.
    if [[ ! -f "${BIN_PATH}" ]]; then
        echo "Error: Firmware binary not found: ${BIN_PATH}" >&2
        exit 1
    fi

    # Accept either esptool.py (pip legacy entry point) or esptool (modern entry point).
    ESPTOOL_CMD=""
    if command -v esptool.py >/dev/null 2>&1; then
        ESPTOOL_CMD="esptool.py"
    elif command -v esptool >/dev/null 2>&1; then
        ESPTOOL_CMD="esptool"
    else
        echo "Error: esptool.py not found in PATH (install via: pip3 install esptool)." >&2
        exit 1
    fi

    # Flash the application image at 0x10000 (standard ESP32-S3 Arduino/PlatformIO app
    # partition offset) using compressed transfers (-z) and automatic bootloader reset.
    echo "==> Flashing ${BIN_PATH} to ESP32-S3 via ${ESPTOOL_CMD}..."
    "${ESPTOOL_CMD}" \
        --chip esp32s3 \
        --port "${PORT}" \
        --baud "${BAUD}" \
        --before default_reset \
        --after hard_reset \
        write_flash -z 0x10000 "${BIN_PATH}"

    if [[ "${OPEN_MONITOR}" -eq 1 ]]; then
        echo "==> Opening serial monitor (press Ctrl+A then K to exit screen)..."
        screen "${PORT}" 115200
    fi
fi

echo "==> Flash complete."
