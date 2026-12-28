#!/usr/bin/env python3
"""Runs a self-test firmware in QEMU until it prints its result."""

import glob
import shutil
import subprocess
import sys
import threading

IDLE_TIMEOUT = 15  # seconds without output
TOTAL_TIMEOUT = 75

found = [shutil.which("qemu-system-riscv32")] + glob.glob(
    "/opt/toolchains/zephyr-sdk-*/hosttools/sysroots/*/usr/bin/qemu-system-riscv32")
qemu = next((q for q in found if q), None)
if qemu is None:
    sys.exit("qemu-system-riscv32 not found: run this inside the dev container")

proc = subprocess.Popen(
    [qemu, "-nographic", "-machine", "virt", "-bios", "none", "-m", "256", "-kernel", sys.argv[1]],
    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True, errors="replace")


def watchdog():
    timer = threading.Timer(IDLE_TIMEOUT, proc.kill)
    timer.start()
    return timer


total = threading.Timer(TOTAL_TIMEOUT, proc.kill)
total.start()
timer = watchdog()
result = 1
for line in proc.stdout:
    timer.cancel()
    timer = watchdog()
    print(line, end="", flush=True)
    if "SELFTEST " in line:
        result = 0 if "SELFTEST PASSED" in line else 1
        break
else:
    print(f"no result: silent for {IDLE_TIMEOUT} s or running for {TOTAL_TIMEOUT} s")
timer.cancel()
total.cancel()
proc.kill()
sys.exit(result)
