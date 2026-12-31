#!/usr/bin/env python3
"""Tests the rules in QEMU with simulated inputs. The scenarios run at the same time.

rules.py zephyr.elf [--no-assembly]: for a firmware without CONFIG_APP_ASSEMBLY, everything that needs no function
"""

import calendar
import datetime
import re
import sys
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

from board import Board, call, check_numbers, reply

def at(text):
    """Sets the simulated clock to this time in the zone +8"""
    return f"/sim time {calendar.timegm(time.strptime(text, '%Y-%m-%d %H:%M:%S')) - 8 * 3600}"


ASSEMBLY = "--no-assembly" not in sys.argv
ZONE = "/timezone +8"
# Its result is a value for conditions. It fails while the button is on.
LEVEL = "function load <<EOF\n.func read_level\nli a0, button\ncall read_pin\nbnez a0, bad\nret\nbad:\nfail 7\nEOF"
SQUARE = "function load <<EOF\n.func square\nmul a0, a0, a0\ncall notify_user\nret\nEOF"
# A command, and then steps: a line for the firmware, or seconds to wait, or the expected state of
# the LED. /sim makes the next reading happen at once.
HOT, COLD = "/sim temp.die_temp 45", "/sim temp.die_temp 25"
SCENARIOS = {
    "for, else": ["rule create x when temp.die_temp -gt 40 for 2 do pin led on else pin led off",
                  "off", HOT, 1.5, "off", 2.2, "on", COLD, 1.3, "off", HOT, 1.5, COLD, 1.5, HOT, 1.5, "off", 2, "on"],
    "another limit for the way back": ["rule create x when temp.die_temp -gt 40 for 1 do pin led on else when temp.die_temp -lt 30 for 2 do pin led off",
              "off", HOT, 2.5, "on", "/sim temp.die_temp 35", 3.5, "on", COLD, 1.5, "on", 2.2, "off", HOT, 2.5, "on"],
    "and": ["rule create x when temp.die_temp -gt 40 and button -eq 1 do pin led on else pin led off",
            "/sim button on", 0.2, "off", HOT, 1.3, "on", "/sim button off", 0.2, "off"],
    "or binds less than and": ["rule create x when button on or temp.die_temp -ge 20 && temp.die_temp <= 22 do pin led on else pin led off",
                               "off", "/sim button on", 0.2, "on", "/sim button off", 0.2, "off", "/sim temp.die_temp 21", 1.3, "on"],
    "range, inverted": ['rule create x when "temp.die_temp -ge 20" -a "temp.die_temp -lt 30" do { pin led off; } else { pin led on; }',
                        0.1, "off", HOT, 1.3, "on", "/sim temp.die_temp 10", 1.3, "on", COLD, 1.3, "off"],
    "cases": ["rule create x when temp.die_temp -gt 60 do pin led on else when temp.die_temp -gt 40 do pin led blink 1000 else pin led off",
              "off", "/sim temp.die_temp 70", 1.3, "on", 1.1, "on", HOT, 1.2, "blink 1000", COLD, 1.3, "off"],
    "the actions go on": ["rule create x when button do pin led on; sleep 1.5; pin led off",
                          "/sim button on", 0.2, "on", "/sim button off", 0.5, "on", 1.2, "off",
                          # again before the end: starts from the beginning
                          "/sim button on", 0.2, "/sim button off", 1, "/sim button on", 0.2, "/sim button off", 1, "on", 1, "off"],
    "every": ["rule create x every 2 do pin led on; sleep 500ms; pin led off", 0.2, "on", 0.6, "off", 1.4, "on", 0.6, "off", 1.4, "on"],
    "when every, with full sleeps": ["rule create x every 2 do pin led on; sleep 0.5; pin led off; sleep 1.5", 0.2, "on", 0.6, "off", 1.4, "on", 0.6, "off", 1.4, "on"],
    "when after": ["rule create x after 1 do pin led on", 0.3, "off", 1, "on", "idle"],
    "after": ["rule create x after 1.5s do pin led on", "! led on leds 0", 0.1, "on", "! led off leds 0", 0.1, "off", 1.6, "on", "idle"],
    "after, with steps": ["rule create x after 1 do pin led on; sleep 1; pin led off; notify all is done", 1.3, "on", 1.1, "off", "idle",
                          "notify: all is done"],
    "stop in between": ["rule create x after 0.2 do pin led on; sleep 30; pin led off", 0.5, "on", "! rule rm x", 0.1, "off", "idle"],
    "a function as a value": ["rule create x when read_level -lt 100 for 1 do pin led on else pin led off", 0.3, "off", 1.2, "on", "/sim button on", 1.2, "on", 2.5, "off",
                              "waits", "/sim button off", 1.3, "off", 1.2, "on"],
    "the same function in two cases": ["rule create x when read_level -gt 5 do pin led off else when read_level -eq 0 and temp.die_temp -gt 20 do pin led on", 0.3, "on"],
    "a number for a function": ["rule create x when button do call square 0x10", "/sim button on", 0.3, "notify: 256"],
    "a sensor value for a function": ["rule create x when button do call square temp.die_temp", "/sim temp.die_temp -4.6", "/sim button on", 0.3, "notify: 25"],
    "an argument without a value": ["rule create x every 1 do pin led on; call square co2.co2", 0.3, "off", "waits", "/sim co2.co2 400", 0.3, "on"],
    "at": ["rule create x at 07:00 do pin led on; sleep 1; pin led off", "waits", ZONE, "waits", at("2026-12-30 06:59:58"), 0.2, "off", 2, "on", 1.2, "off",
           at("2026-12-31 06:59:59"), 1.3, "on"],
    "at, days": ["rule create x at 7:00, 19:30 mon-wed,sat do pin led toggle", ZONE, at("2026-12-30 19:29:59"), 1.3, "on",  # a Wednesday
                 at("2026-12-31 06:59:59"), 1.3, "on", at("2027-01-01 19:29:59"), 1.3, "on", at("2027-01-02 06:59:59"), 1.3, "off"],
    "at, not in the same minute": ["rule create y after 9h do pin led off", ZONE, at("2026-12-30 07:00:10"), "! rule create x at 07:00 do pin led on", 0.5, "off"],
    "at, once": ["rule create x at 07:00 once do pin led on; sleep 1; pin led off", ZONE, at("2026-12-30 06:59:59"), 1.3, "on", 1.2, "off", "idle"],
    "clock": ["rule create x when clock -ge 22:00 or clock -lt 06:00 do pin led on else pin led off", ZONE, at("2026-12-30 21:59:59"), 0.2, "off", 1.3, "on",
              at("2026-12-31 05:59:59"), 0.2, "on", 1.3, "off"],
    "clock and a pin": ["rule create x when clock -ge 18:00 and button on do pin led on; sleep 1; pin led off", ZONE, "/sim button on", at("2026-12-30 17:00:00"),
                        0.3, "off", at("2026-12-30 18:30:00"), 0.3, "on"],
    "analog": ["rule create x when analog0.voltage -gt 2 do pin led on else when analog0.voltage -lt 1.5 do pin led off", "/sim analog0.voltage 1.0", 0.4, "off",
               "/sim analog0.voltage 2.1", 0.4, "on", "/sim analog0.voltage 1.7", 0.4, "on", "/sim analog0.voltage 1.4", 0.4, "off"],
    "decimals": ["rule create x when temp.die_temp -gt 24.5 and temp.die_temp -lt 25.25 do pin led on else pin led off", 0.1, "on", "/sim temp.die_temp 24.5", 0.1, "off",
                 "/sim temp.die_temp 24.6", 0.1, "on", "/sim temp.die_temp 25.25", 0.1, "off"],
    "sensor": ["rule create x when co2.co2 -lt 500 do pin led on else pin led off", "waits", 0.2, "off", "/sim co2.co2 400", 1.3, "on", "/sim co2.co2 501", 1.3, "off",
               "/sim co2.co2 499", 1.3, "on"],
    "toggle": ["rule create x when button do pin led toggle", "off", "/sim button on", 0.1, "on", 0.3, "on", "/sim button off", 0.1, "on",
               "/sim button on", 0.1, "off", "/sim button off", 0.1, "off"],
    "two rules for one pin": ["rule create x when button do pin led on", "! rule create y when temp.die_temp -gt 40 do pin led off", "/sim button on", 0.1, "on",
                              HOT, 1.3, "off", "/sim button off", 0.1, "/sim button on", 0.1, "on"],
    "call": ["rule create x when button do function call write_i2c0 0x50 0x30 7 1; pin led on; call read_i2c0 0x51 0 1; pin led off", "! i2c write i2c0 50 30 0",
             "/sim button on", 0.2, "on", "! i2c read i2c0 50 30 1", "log: 00000000: 07 "],
}

ERRORS = {
    "rule create x when": "there is no input ''", "rule create x when temp": "'temp' alone is no input, it needs one of its values. Only for conditions, a number: temp.die_temp in degrees C", "rule create x when temp do pin led on": "'temp' alone is no input", "rule create x when temp.die_temp -gt": "'' must be a number",
    "rule create x when temp.die_temp -gt 4x do pin led on": "'4x' must be a number", "rule create x when hum -gt 4 do pin led on": "there is no input 'hum', only clock led water_pump button temp.die_temp analog0.voltage",
    "rule create x when temp.die_temp -gt 4 pin led on": "'pin' comes where do", "rule create x when temp.die_temp -gt 4 for x do pin led on": "'x' must be a time for for",
    "rule create x when temp.die_temp -gt 4 do pin lamp on": "there is no pin 'lamp'", "rule create x when temp.die_temp -gt 4 do pin button on": "button is an input", "rule create x every 1 do pin temp on": "temp is a sensor: only for conditions",
    "rule create x when temp.humidity -gt 4 do pin led on": "there is no input 'temp.humidity'", "rule create x when button.on -gt 4 do pin led on": "there is no input",
    "rule create x when temp.die_temp -gt 1.x do pin led on": "'1.x' must be a number",
    "rule create x when temp.die_temp -gt 4 do pin led maybe": "'maybe' must be on, off, toggle or blink", "rule create x when temp.die_temp -gt 4 do pin led blink 5": "at least 20",
    "rule create x when temp.die_temp -gt 4 do i2c scan": "'i2c' is not possible here. The actions are pin PIN on|off|toggle", "rule create x when temp.die_temp -gt 4 do": "'' is not possible",
    "rule create x when temp.die_temp -gt 4 do pin led on pin led off": "'pin' is not expected there", "rule create x when temp.die_temp -gt 4 do notify": "notify needs a text",
    "rule create x when temp.die_temp -gt 4 do pin led on until temp.die_temp -lt 2 do pin led off": "'until' is not expected",
    "rule create x every 2 do pin led on; sleep 2.1": "at least as long as all sleep", "rule create x every 0 do pin led on": "at least 10ms", "rule create x every do pin led on": "'do' must be a time",
    "rule create x after 8000000 do pin led on": "must be a time", "rule create x after 5 do sleep 99999999999": "must be a time for sleep",
    "rule create x every 1 do pin led on; sleep 500us": "must be a time for sleep", "rule create x every 1 do pin led on; sleep 0.0005; pin led off": "write a function",
    "rule create x when " + "button on and " * 13 + "button on do pin led on": "more than 12 comparisons",
    "rule create x when temp.die_temp -gt 4 do " + "notify " + "x" * 100: "longer than",
    "rule create x when " + "button do pin led on else when " * 6 + "button do pin led on": "more than 6 cases",
    "rule create when temp.die_temp -gt 4 do pin led on": "the name is missing before 'when'", "rule create led on temp.die_temp -gt 45 off temp.die_temp -lt 42": "After it comes when",
    "rule create x": "After it comes when CONDITION", "rule create a.b every 1 do pin led on": "may only have letters", "rule create " + "x" * 32 + " every 1 do pin led on": "1 to 31",
    "rule create x at": "'' must be a time of the day", "rule create x at 7 do pin led on": "'7' must be a time", "rule create x at 24:00 do pin led on": "'24:00' must be",
    "rule create x at 07:00,08:00 once do pin led on": "once needs a single time", "rule create x at 07:00 foo do pin led on": "'foo' comes where do", "rule create x at 07:00 1:00 2:00 3:00 4:00 do pin led on": "more than 4 times",
    "rule create x every 1 do when temp.die_temp -gt 30 do pin led on": "a rule with when is checked all the time",
    "rule create x when i2c0 -gt 1 do pin led on": "is an I2C bus", "rule create x every 1 do pin i2c0 on": "is an I2C bus",
    "rule create x every 1 do call": "call needs the name", "rule create x every 1 do call nope": "there is no 'nope' to call", "rule create x every 1 do call read_i2c0 1": "needs 3 numbers",
    "rule create x every 1 do call read_i2c0 a 1 2": "'a' is not a number", "rule create x every 1 do call read_pin led; call read_pin led; call read_pin led": "more than 2 functions",
    "rule create x every 1 do call read_i2c0 nope.x 1 2": "a value such as temp.die_temp",
}


if not ASSEMBLY:
    SCENARIOS = {name: steps for name, steps in SCENARIOS.items() if not re.search("call|read_level", steps[0])}
    ERRORS = {command: error for command, error in ERRORS.items() if " call" not in command and "function" not in error}
    ERRORS |= {"rule create x every 1 do pin led on; sleep 0.0005; pin led off": "at least 10ms"}
    ERRORS |= {"rule create x every 1 do call read_pin led": "'call' is not possible here", "function manual": "is not an available command",
               "rule create x when read_level -gt 1 do pin led on": "there is no input 'read_level'"}


def start():
    board = Board(sys.argv[1])
    board.wait(r"type /help for help\n")
    board.wait(r"> ")
    board.say("/model x")
    return board


def load(board, function):
    out = board.say("load it", [call("function manual"), call(function), reply("fine")])[0]
    assert "ok: " in out, out


def led(board):
    while True:
        m = re.search(r"pin led \(GPIO8\): (\w+)", board.say("! status")[0])
        if m:  # not if a notification came in between
            return m[1]


def scenario(name):
    board = start()
    try:
        command, *steps = SCENARIOS[name]
        for name_of, function in {"read_level": LEVEL, "square": SQUARE}.items():
            if name_of in command:
                load(board, function)
        out = board.say("! " + command)[0]
        assert re.search(r"ok: [xy] is ", out), out
        for i, step in enumerate(steps):
            where = f"{command}\nstep {i} {step!r} of {steps}"
            if isinstance(step, (int, float)):
                time.sleep(step)
            elif step in ("on", "off"):
                assert led(board) == step, where
            elif step == "waits":
                time.sleep(0.1)
                assert "It waits for a value or the time" in board.say("! status")[0], where
            elif step == "idle":
                assert "no rules are active" in board.say("! status")[0], where
            elif step.startswith("blink"):
                half = int(step.split()[1]) / 1000
                states = []
                for _ in range(4):
                    states.append(led(board))
                    time.sleep(half)
                assert states in (["on", "off"] * 2, ["off", "on"] * 2), (where, states)
            elif step.startswith("log: "):
                assert step[5:] in board.log, (where, board.log[-300:])
            elif step.startswith("notify: "):
                board.say("")
                assert "[notify] x: " + step[8:] in board.log, (where, board.log[-300:])
            else:
                board.say(step)
    finally:
        board.proc.kill()
    return name


def errors():
    board = start()
    try:
        for command, expected in ERRORS.items():
            out = board.say("! " + command)[0]
            assert expected in out and "error: " in out, (command, out)
        assert "no rules are active" in board.say("/status")[0]
        # Replacing, and what status shows
        assert "ok: a is active" in board.say("! rule create a when temp.die_temp -gt 4 do pin led on")[0]
        assert "ok: a is active" in board.say("! rule create a every 5 do pin led on; sleep 1; pin led off")[0]
        out = board.say("/status")[0]
        assert "\nactive: rule create a every 5 do pin led on; sleep 1; pin led off" in out and "temp.die_temp -gt 4" not in out, out
        listed = board.say("! rule list")[0]
        assert "active: rule create a every 5 do pin led on; sleep 1; pin led off" in listed and "temp:" not in listed, listed
        assert "there is no rule 'b', only a" in board.say("! rule rm b")[0]
        assert not ASSEMBLY or "a is a rule, not a function. To delete it: rule rm a" in board.say("! function rm a")[0]
        assert "ok: rule a is deleted, its pins are off" in board.say("! rule rm a")[0]
        out = board.say("! rule")[0]
        assert "\nrule create NAME every SECONDS do ACTIONS - " in out and ": rule rm NAME - " in out and "error" not in out and "active" not in out, out
        # Without create, or with add. Names of several words.
        assert "ok: a is active, also" in board.say("! rule a every 5 do pin led on")[0]
        assert "ok: a is active, also" in board.say("! rule add a every 6 do pin led on")[0]
        assert "active: rule create a every 6 do pin led on\n" in board.say("! rule list")[0] + "\n" and "ok: rule a is" in board.say("! rule rm a")[0]
        assert "ok: light_on is waiting" in board.say("! rule create light on after 2h do notify x")[0]
        assert "ok: light_on is waiting" in board.say("! rule create \"light on\" after 2h do notify x")[0]
        assert "active: rule create light_on after 2h do notify x" in board.say("/status")[0]
        assert not ASSEMBLY or "Rules of rule create are always saved" in board.say("! function save light_on")[0]
        assert "ok: rule light_on is deleted" in board.say("! rule rm light on")[0]
        # Hints
        assert "Rule a switches" not in board.say("! rule create b after 2h do notify x")[0]
        assert "Rule c switches" not in board.say("! rule create c every 5 do pin led on")[0]
        out = board.say("! rule create d after 100 do pin led off")[0]
        assert "Rule c switches the same pin" in out and "after a restart" not in out, out
        for name in "bcd":
            board.say(f"! rule rm {name}")
        # Time zones and dates
        assert "time: not known yet" in board.say("/status")[0]
        board.say(at("2026-12-30 07:05:00"))
        assert "the user must set the time zone, for example /timezone +8" in board.say("/status")[0]
        for bad in ("x", "+15", "-13", "+5:60", "8a", ""):
            assert "Usage: /timezone +8" in board.say(f"/timezone {bad}")[0], bad
        for zone, expected in {"+8": "2026-12-30 07:05 wed", "-3:30": "2026-12-29 19:35 tue", "UTC+5:30": "2026-12-30 04:35 wed", "0": "2026-12-29 23:05 tue"}.items():
            assert "Time: " + expected in board.say(f"/timezone {zone}")[0], (zone, board.log[-200:])
        for days in range(0, 30000, 397):
            day = datetime.date(1990, 1, 1) + datetime.timedelta(days)
            board.say(f"/sim time {calendar.timegm(day.timetuple()) + 60}")
            assert f"time: {day} 00:01 {day.strftime('%a').lower()}" in board.say("! status")[0], day
        board.say("/timezone +8")
        board.say(at("2026-12-30 07:05:00"))
        # Sensors are read when somebody asks
        for temp in ("31", "32", "-5", "24.5", "-0.25", "25"):
            assert f"temp.die_temp: {temp} degrees C" in board.say(f"/sim temp.die_temp {temp}")[0] + board.say("! status")[0], temp
        assert "co2: does not answer" in board.say("! status")[0]
        assert "ok: air is active" in board.say("! rule create air when co2.co2 -gt 1000 and temp.die_temp -gt 0 do pin led on")[0]
        time.sleep(0.1)
        assert "It waits for a value" in board.say("! rule list")[0]
        board.say("/sim co2.co2 700")
        time.sleep(0.1)
        assert "It waits for a value" not in board.say("! rule list")[0] and "co2.co2: 700 ppm" in board.say("! status")[0]
        board.say("! rule rm air")
        # Notifications, now with the time
        board.say("! rule create warm when temp.die_temp -gt 20 do notify it's warm; notify \"second text\"")
        board.wait(r"\[notify\] 07:05 warm: second text\n> ")
        assert "[notify] 07:05 warm: it's warm" in board.log, board.log[-500:]
        text = board.say("hello", [reply("hello")])[1][0]["messages"][-1]["content"]
        assert "new: warm notified the user: second text, 1 times" in text, text
        # What is kept over a restart, with everything that it needs
        assert "also after" not in board.say("! rule create c after 100 do pin led on")[0]
        assert "do pin led on (gone after a restart)" in board.say("! rule list")[0] + "\n"
        assert "ok: c is waiting for its time, also after a restart" in board.say("! rule create c at 07:06 once do pin led on")[0]
        assert "07:06 once do pin led on\n" in board.say("! rule list")[0] + "\n"
        board.say(at("2026-12-30 07:05:59"))
        time.sleep(1.5)
        assert "07:06" not in board.say("! rule list")[0] + "\n"
        if ASSEMBLY:
            load(board, LEVEL)
        assert "only clock led water_pump button temp.die_temp analog0.voltage co2.co2" + " read_level" * ASSEMBLY in board.say("! rule create x when level -gt 1 do pin led on")[0]
        # Tests, also of what is there already. The rule from before comes back.
        value, now = ("read_level", ". Now read_level is 0") if ASSEMBLY else ("temp.die_temp", "")
        first, second = f"rule create low when {value} -lt 100 do pin led on", f"rule test low when {value} -lt 50 do pin led off"
        assert not ASSEMBLY or "read_level: not saved" in board.say("! function list")[0]
        assert "ok: low is active, also after a restart" in board.say("! " + first)[0]
        assert not ASSEMBLY or "read_level: saved" in board.say("! function list")[0]
        out = board.say("! " + second)[0]
        assert "ok: low is active as a test, gone after a restart. Only if the user wants to keep it: rule create low" in out, out
        out = board.say("! rule list")[0] + "\n"
        assert f"active: {second} (after a restart again: {first})" in out and out.count(first) == 1 and "not active" not in out, out
        assert not ASSEMBLY or "Rules of rule create are always" in board.say("! function save low")[0]
        out = board.say("! rule rm low")[0]
        assert "the test is over, now the rule from before is back:\nok: low is active, also" in out, out
        assert f"active: {first}{now}\n" in board.say("! rule list")[0] + "\n"
        board.say("! " + second)
        assert "ok: low is active, also" in board.say("! " + second.replace("test", "create"))[0]
        assert f"active: {second.replace('test', 'create')}{now[:5]}" in board.say("! rule list")[0] + "\n" and "-lt 100" not in board.say("! rule list")[0] + "\n"
        # A test that ends by itself
        board.say("! rule test low after 0.1 do pin led off")
        time.sleep(0.3)
        assert f"saved, but not active: rule create low when {value} -lt 50" in board.say("! rule list")[0] + "\n"
        assert "ok: rule low is deleted" in board.say("! rule rm low")[0] and " low " not in board.say("! rule list")[0] + "\n"
        # Replacing it with one that cannot be kept
        board.say("! " + first)
        board.say("! rule create low after 0.1 do pin led off")
        time.sleep(0.3)
        assert " low " not in board.say("! rule list")[0] + "\n"
        out = board.say("! rule test t every 9 do pin led off")[0]
        assert "ok: t is active as a test" in out and "every 9 do pin led off (gone after a restart)" in board.say("! rule list")[0] + "\n", out
        assert "ok: rule t is deleted" in board.say("! rule rm t")[0]
        assert not ASSEMBLY or "there is no function 'nope', only" in board.say("! function save nope")[0]
        assert "the rule is too long" in board.say("! rule create long every 1 do " + "pin led on; " * 18 + "pin led off")[0]
        # Too many
        for i in range(12):
            board.say(f"! rule create r{i} every 1 do call read_pin led" if i < 8 and ASSEMBLY else f"! rule create r{i} every 1 do pin led off")
        if ASSEMBLY:
            assert "too many rules or functions" in board.say("! rule create more every 1 do call read_pin led")[0]
            assert "ok: r1 is active" in board.say("! rule create r1 every 2 do call read_pin led")[0]
        else:  # the LLM is not told about them
            body = board.say("hello", [reply("hello")])[1][0]
            check_numbers(body["messages"][0]["content"])
            told = body["messages"][0]["content"] + body["tools"][0]["function"]["description"] + board.say("! rule manual")[0]
            assert not re.search(r"\bfunctions?\b|assembl|FUNCTION|read_i2c0|\{", told), told
        assert "too many rules" in board.say("! rule create more every 1 do pin led on")[0]
    finally:
        board.proc.kill()
    return "errors, status, notifications, tests, what is kept"


def main():
    failed = 0
    with ThreadPoolExecutor(8) as pool:
        jobs = [pool.submit(errors)] + [pool.submit(scenario, name) for name in SCENARIOS]
        for job in jobs:
            try:
                print(f"[PASS] {job.result()}", flush=True)
            except (AssertionError, TypeError) as e:
                failed += 1
                print(f"[FAIL] line {traceback.extract_tb(e.__traceback__)[-1].lineno}: {str(e)[:900]}", flush=True)
    print("RULE TEST FAILED" if failed else "RULE TEST PASSED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
