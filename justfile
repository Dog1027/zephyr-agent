set allow-duplicate-variables
set allow-duplicate-recipes

import "zephyr.just"

# --- Board-specific settings (edit per project) ---
board := "esp32c3_devkitc/esp32c3"
baud  := "921600"
# Serial port. The host's /dev is mounted at /host/dev in the dev container, so use
# /host/dev/... here; a /host/dev/serial/by-id/... path is stable across re-plugs.
# USB-UART bridge boards (CP210x/CH340, e.g. ESP32-C3-DevKitC) show up as ttyUSB*;
# boards wired to the native USB-Serial-JTAG (many ESP32-C3/S3/C6 modules) show up as ttyACM*.
# One-off override: just port=/host/dev/ttyACM0 flash
port  := "/host/dev/ttyACM0"

# Reset sequence for native USB (ttyACM*). Remove this line for USB-UART boards (ttyUSB*).
export ESPTOOL_CFGFILE := justfile_directory() / "esptool.cfg"

flash_args := "--esp-device " + port + " --esp-baud-rate " + baud

# Open serial monitor
monitor:
    {{west}} espressif monitor -p {{port}}

# Host tests for the assembler (no board needed)
test-asm:
    python3 {{topdir}}/tests/rvasm/run_tests.py
