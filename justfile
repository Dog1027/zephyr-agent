set allow-duplicate-variables
set allow-duplicate-recipes

import "zephyr.just"

# --- Board-specific settings (edit per project) ---
# esp32c3 or esp32c6, for example: just chip=esp32c3 run
chip  := "esp32c6"
board := if chip == "esp32c3" { "esp32c3_devkitc/esp32c3" } else { "xiao_esp32c6/esp32c6/hpcore" }
build_dir := topdir / "build-" + chip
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

# Build, flash and monitor a test firmware: just board-test selftest
board-test name: check-env
    {{west}} build -b {{board}} -d {{build_dir}}-{{name}} {{app_dir}} -- -DEXTRA_CONF_FILE={{name}}.conf
    {{west}} flash -d {{build_dir}}-{{name}} {{flash_args}}
    {{west}} espressif monitor -p {{port}} -e {{build_dir}}-{{name}}/zephyr/zephyr.elf

# Host tests for the JSON code (no board needed)
test-json:
    gcc -std=c11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I{{app_dir}}/include {{app_dir}}/src/llm/minijson.c {{topdir}}/tests/minijson/test_minijson.c -o /tmp/test_minijson
    /tmp/test_minijson

# HTTP client against a fake server on this PC (no board needed)
test-http: check-env
    {{west}} build -b native_sim/native/64 -d {{topdir}}/build-http {{topdir}}/tests/llm_http
    python3 {{topdir}}/tests/llm_http/run.py {{topdir}}/build-http/zephyr/zephyr.exe

# Runtime self-test, rules and chat with a scripted LLM in QEMU, all at once (no board needed)
test-qemu: check-env
    #!/usr/bin/env bash
    set -euo pipefail
    {{west}} build -b qemu_riscv32 -d {{topdir}}/build-qemu {{app_dir}} -- -DEXTRA_CONF_FILE=selftest.conf
    {{west}} build -b qemu_riscv32 -d {{topdir}}/build-qemu-chat {{app_dir}} -- -DCONFIG_DEVICE_SHELL=y -DCONFIG_KERNEL_SHELL=y \
        -DLLM_HELP_DIR=../tests/qemu/llm_help
    {{west}} build -b qemu_riscv32 -d {{topdir}}/build-qemu-rules {{app_dir}} -- -DCONFIG_APP_FUNCTION=n
    {{west}} build -b qemu_riscv32 -d {{topdir}}/build-qemu-functions {{app_dir}} -- -DCONFIG_APP_RULE=n
    {{west}} build -b qemu_riscv32 -d {{topdir}}/build-qemu-commands {{app_dir}} -- -DCONFIG_APP_RULE=n -DCONFIG_APP_FUNCTION=n \
        -DCONFIG_APP_MEMORY=n
    cd {{topdir}}/tests/qemu
    python3 run.py {{topdir}}/build-qemu/zephyr/zephyr.elf & selftest=$!
    python3 chat.py {{topdir}}/build-qemu-chat/zephyr/zephyr.elf & chat=$!
    python3 rules.py {{topdir}}/build-qemu-chat/zephyr/zephyr.elf & rules=$!
    python3 rules.py {{topdir}}/build-qemu-rules/zephyr/zephyr.elf --no-assembly & no_assembly=$!
    python3 without_rules.py {{topdir}}/build-qemu-functions/zephyr/zephyr.elf & no_rules=$!
    python3 without_rules.py {{topdir}}/build-qemu-commands/zephyr/zephyr.elf --no-assembly --no-memory & only_commands=$!
    failed=0
    for test in $selftest $chat $rules $no_assembly $no_rules $only_commands; do wait $test || failed=1; done
    exit $failed

# Rate a real LLM with fixed questions in QEMU, before using it on the board:
# just eval qwen3.5-dflash2:9b, with --all for all questions
eval model *args: check-env
    {{west}} build -b qemu_riscv32 -d {{topdir}}/build-qemu-eval {{app_dir}}
    python3 {{topdir}}/tests/llm/eval.py {{topdir}}/build-qemu-eval/zephyr/zephyr.elf {{model}} {{args}}
