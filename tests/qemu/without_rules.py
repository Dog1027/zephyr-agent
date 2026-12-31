#!/usr/bin/env python3
"""What is left without rules, in QEMU: commands, and functions that run once.

without_rules.py zephyr.elf [--no-assembly]: for a firmware without CONFIG_APP_RULES, and maybe without CONFIG_APP_ASSEMBLY
"""

import re
import sys

from board import Board, call, check_numbers, reply

ASSEMBLY = "--no-assembly" not in sys.argv
DOUBLE = "function load <<EOF\n.func double\nadd a0, a0, a0\nret\nEOF"


def main():
    b = Board(sys.argv[1])
    try:
        b.wait(r"type /help for help\n")
        b.wait(r"> ")
        b.say("/model x")
        # Nothing that the LLM is told mentions what is missing
        body = b.say("hello", [reply("hello")])[1][0]
        system = body["messages"][0]["content"]
        told = system + body["tools"][0]["function"]["description"] + body["messages"][-1]["content"] + b.say("! status -h")[0]
        missing = r"\brules?\b|condition|\{" + ("" if ASSEMBLY else r"|\bfunctions?\b|assembl|read_i2c0")
        found = re.search(missing, told, re.I)
        assert not found, told[max(0, found.start() - 100):found.end() + 100]
        check_numbers(system)
        assert "\n- led: " in system and "led on leds 0" in system and "temp.die_temp in degrees C" in system, system
        for command in ["rule list"] + ["function list"] * (not ASSEMBLY):
            assert "is not an available command" in b.say("! " + command)[0], command
        print("[PASS] what the LLM is told")

        out, req = b.say("on", [call("led on leds 0"), reply("fine")])
        assert "led (GPIO8): on" in b.say("/status")[0], out
        assert "ok" in b.say("! i2c write i2c0 50 40 01 2c")[0] and "01 2c" in b.say("! i2c read i2c0 50 40 2")[0]
        assert "temp.die_temp: 31 degrees C" in b.say("/sim temp.die_temp 31")[0] + b.say("! status")[0]
        assert "error: " not in b.say("! memory create note the pump is new")[0]
        assert "the pump is new" in b.say("hello", [reply("hello")])[1][0]["messages"][0]["content"]
        print("[PASS] commands")

        if ASSEMBLY:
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
    print("TEST WITHOUT RULES PASSED")


if __name__ == "__main__":
    main()
