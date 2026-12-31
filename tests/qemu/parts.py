#!/usr/bin/env python3
"""The parts of the firmware that can be left out: what is left without them, and that they stay apart. In QEMU.

parts.py zephyr.elf [--no-function] [--no-memory]: for a firmware without CONFIG_APP_RULE, and maybe also without
CONFIG_APP_FUNCTION or CONFIG_APP_MEMORY. Without only CONFIG_APP_FUNCTION, see rules.py.
"""

import itertools
import re
import sys
from pathlib import Path

from board import Board, call, check_numbers, reply

APP = Path(__file__).resolve().parents[2] / "app"
LLM = APP / "llm"
sys.path.insert(0, str(LLM))
from expand import expand  # noqa: E402

FUNCTION = "--no-function" not in sys.argv
MEMORY = "--no-memory" not in sys.argv
DOUBLE = "function load <<EOF\n.func double\nadd a0, a0, a0\nret\nEOF"


# Who may use the headers of a folder in app/src/, besides the folder itself. The compiler does not mind.
PRIVATE = {"rule": ("commands/", "selftest.c"), "function": ("commands/", "selftest.c"), "commands": ("chat/shell.c",)}


def check_includes():
    """The parts are only known by the headers in app/include/"""
    src = APP / "src"
    owner = {h.name: folder for folder in PRIVATE for h in (src / folder).rglob("*.h")}
    assert {"runtime.h", "fasm.h", "commands.h"} <= set(owner), owner
    wrong = []
    for file in [*src.rglob("*.[ch]"), *(APP / "include").glob("*.h")]:
        name = file.relative_to(src).as_posix() if file.is_relative_to(src) else file.name
        for header in re.findall(r'^\s*#\s*include\s+["<]([^">]+)', file.read_text(encoding="utf-8"), re.M):
            folder = owner.get(header.split("/")[-1])
            if folder and not name.startswith((folder + "/", *PRIVATE[folder])):
                wrong.append(f"{name} includes {header}")
    assert not wrong, "only for its own part: " + ", ".join(wrong)


def check_all_prompts():
    """The steps are numbered correctly with any parts, also those that no test builds"""
    text = (LLM / "prompt/system.txt").read_text(encoding="utf-8")
    for chosen in itertools.product([True, False], repeat=3):
        parts = [p for p, on in zip(["rules", "functions", "memory"], chosen) if on]
        system = expand(text, parts)
        check_numbers(system)
        assert ("memory create" in system) == ("memory" in parts), (parts, system)


def main():
    check_includes()
    print("[PASS] the parts stay apart")
    check_all_prompts()
    print("[PASS] the prompt with any parts")
    b = Board(sys.argv[1])
    try:
        b.wait(r"type /help for help\n")
        b.wait(r"> ")
        b.say("/model x")
        # Nothing that the LLM is told mentions what is missing
        body = b.say("hello", [reply("hello")])[1][0]
        system = body["messages"][0]["content"]
        told = system + body["tools"][0]["function"]["description"] + body["messages"][-1]["content"] + b.say("! status -h")[0]
        missing = r"\brules?\b|condition|\{" + ("" if FUNCTION else r"|\bfunctions?\b|assembl|read_i2c0") + ("" if MEMORY else r"|memory|you remember")
        found = re.search(missing, told, re.I)
        assert not found, told[max(0, found.start() - 100):found.end() + 100]
        check_numbers(system)
        assert "\n- led: " in system and "led on leds 0" in system and "temp.die_temp in degrees C" in system, system
        for command in ["rule list"] + ["function list"] * (not FUNCTION) + ["memory list"] * (not MEMORY):
            assert "is not an available command" in b.say("! " + command)[0], command
        print("[PASS] what the LLM is told")

        out, req = b.say("on", [call("led on leds 0"), reply("fine")])
        assert "led (GPIO8): on" in b.say("/status")[0], out
        assert "ok" in b.say("! i2c write i2c0 50 40 01 2c")[0] and "01 2c" in b.say("! i2c read i2c0 50 40 2")[0]
        assert "temp.die_temp: 31 degrees C" in b.say("/sim temp.die_temp 31")[0] + b.say("! status")[0]
        if MEMORY:
            assert "error: " not in b.say("! memory create note the pump is new")[0]
            assert "the pump is new" in b.say("hello", [reply("hello")])[1][0]["messages"][0]["content"]
        else:
            assert "You cannot remember anything for later conversations" in system, system
        print("[PASS] commands")

        if FUNCTION:
            b.say("/clear")
            out, req = b.say("double", [call("function manual"), call(DOUBLE), call("function call double temp.die_temp"), reply("62")])
            manual, loaded, result = (r["messages"][-1]["content"] for r in req[1:])
            assert "ASSEMBLY MANUAL" in manual and not re.search(r"\brules?\b|condition", manual), manual
            assert loaded.startswith("ok: function double is loaded") and "rule" not in loaded, loaded
            assert result == "ok: double returned 62", result
            assert "ok: read_i2c0 returned 300" in b.say("! function call read_i2c0 0x50 0x40 2")[0]
            assert "ok: function double is loaded" in b.say("again", [call(DOUBLE), reply("fine")])[0]
            assert "ok: function double is deleted" in b.say("! function rm double")[0]
            print("[PASS] functions")
    finally:
        b.proc.kill()
    print("PARTS TEST PASSED")


if __name__ == "__main__":
    main()
