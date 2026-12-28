#!/usr/bin/env python3
"""Runs a self-test firmware in QEMU until it prints its result."""

import glob
import shutil
import subprocess
import sys
import threading

IDLE_TIMEOUT = 15  # seconds without output
TOTAL_TIMEOUT = 75


def find_qemu():
    found = [shutil.which("qemu-system-riscv32")] + glob.glob(
        "/opt/toolchains/zephyr-sdk-*/hosttools/sysroots/*/usr/bin/qemu-system-riscv32")
    qemu = next((q for q in found if q), None)
    if qemu is None:
        sys.exit("qemu-system-riscv32 not found: run this inside the dev container")
    return qemu


def kill_after(proc, seconds):
    timer = threading.Timer(seconds, proc.kill)
    timer.start()
    return timer


def main():
    proc = subprocess.Popen(
        [find_qemu(), "-nographic", "-machine", "virt", "-bios", "none", "-m", "256",
         "-kernel", sys.argv[1]],
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True, errors="replace")
    total = kill_after(proc, TOTAL_TIMEOUT)
    idle = kill_after(proc, IDLE_TIMEOUT)
    result = 1
    for line in proc.stdout:
        idle.cancel()
        idle = kill_after(proc, IDLE_TIMEOUT)
        print(line, end="", flush=True)
        if "SELFTEST " in line:
            result = 0 if "SELFTEST PASSED" in line else 1
            break
    else:
        print(f"no result: silent for {IDLE_TIMEOUT} s or running for {TOTAL_TIMEOUT} s")
    idle.cancel()
    total.cancel()
    proc.kill()
    return result


if __name__ == "__main__":
    sys.exit(main())
