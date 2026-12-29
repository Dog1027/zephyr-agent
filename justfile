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
    python3 {{topdir}}/tests/fasm/run_tests.py

# Build, flash and monitor a test firmware: just board-test hwtest | selftest
board-test name: check-env
    {{west}} build -b {{board}} -d {{topdir}}/build-{{name}} {{app_dir}} -- -DEXTRA_CONF_FILE={{name}}.conf
    {{west}} flash -d {{topdir}}/build-{{name}} {{flash_args}}
    {{west}} espressif monitor -p {{port}} -e {{topdir}}/build-{{name}}/zephyr/zephyr.elf

# Host tests for the JSON code (no board needed)
test-json:
    gcc -std=c11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I{{app_dir}}/include {{app_dir}}/src/minijson.c {{topdir}}/tests/minijson/test_minijson.c -o /tmp/test_minijson
    /tmp/test_minijson

# HTTP client against a fake server on this PC (no board needed)
test-http: check-env
    {{west}} build -b native_sim/native/64 -d {{topdir}}/build-http {{topdir}}/tests/llm_http
    python3 {{topdir}}/tests/llm_http/run.py {{topdir}}/build-http/zephyr/zephyr.exe

# Runtime self-test and chat with a scripted LLM in QEMU (no board needed)
test-qemu: check-env
    {{west}} build -p -b qemu_riscv32 -d {{topdir}}/build-qemu {{app_dir}} -- -DEXTRA_CONF_FILE=selftest.conf
    python3 {{topdir}}/tests/qemu/run.py {{topdir}}/build-qemu/zephyr/zephyr.elf
    {{west}} build -p -b qemu_riscv32 -d {{topdir}}/build-qemu-chat {{app_dir}}
    python3 {{topdir}}/tests/qemu/chat.py {{topdir}}/build-qemu-chat/zephyr/zephyr.elf
    {{west}} build -p -b qemu_riscv32 -d {{topdir}}/build-qemu-i2c {{app_dir}} -- -DEXTRA_CONF_FILE={{topdir}}/tests/qemu/i2c.conf -DEXTRA_DTC_OVERLAY_FILE={{topdir}}/tests/qemu/i2c.overlay
    python3 {{topdir}}/tests/qemu/i2c.py {{topdir}}/build-qemu-i2c/zephyr/zephyr.elf

# Rate a real LLM with fixed questions in QEMU, before using it on the board:
# just eval qwen3.5-dflash2:9b --repeat 3
eval model *args: check-env
    {{west}} build -p -b qemu_riscv32 -d {{topdir}}/build-qemu-chat {{app_dir}}
    python3 {{topdir}}/tests/llm/eval.py {{topdir}}/build-qemu-chat/zephyr/zephyr.elf {{model}} {{args}}
