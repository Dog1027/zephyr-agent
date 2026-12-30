#!/usr/bin/env python3
"""Tests the rules in QEMU with simulated inputs. The scenarios run at the same time."""

import calendar
import datetime
import re
import sys
import time
from concurrent.futures import ThreadPoolExecutor

from board import Board, reply

def at(text):
    """Sets the simulated clock to this time in the zone +8"""
    return f"/sim time {calendar.timegm(time.strptime(text, '%Y-%m-%d %H:%M:%S')) - 8 * 3600}"


ZONE = "/timezone +8"
# A command, and then steps: a line for the firmware, or seconds to wait, or the expected state of
# the LED. The temperature is only read once per second.
HOT, COLD = "/sim temp 45", "/sim temp 25"
SCENARIOS = {
    "for, else": ["rule x when temp -gt 40 for 2 do pin led on else pin led off",
                  "off", HOT, 1.5, "off", 2.2, "on", COLD, 1.3, "off", HOT, 1.5, COLD, 1.5, HOT, 1.5, "off", 2, "on"],
    "until": ["rule x when temp -gt 40 for 1 do pin led on until temp -lt 30 for 2 do pin led off",
              "off", HOT, 2.5, "on", "/sim temp 35", 3.5, "on", COLD, 1.5, "on", 2.2, "off", HOT, 2.5, "on"],
    "and": ["rule x when temp -gt 40 and button -eq 1 do pin led on else pin led off",
            "/sim button on", 0.2, "off", HOT, 1.3, "on", "/sim button off", 0.2, "off"],
    "or binds less than and": ["rule x when button on or temp -ge 20 && temp <= 22 do pin led on else pin led off",
                               "off", "/sim button on", 0.2, "on", "/sim button off", 0.2, "off", "/sim temp 21", 1.3, "on"],
    "range, inverted": ['rule x when "temp -ge 20" -a "temp -lt 30" do { pin led off; } else { pin led on; }',
                        0.1, "off", HOT, 1.3, "on", "/sim temp 10", 1.3, "on", COLD, 1.3, "off"],
    "cases": ["rule x when temp -gt 60 do pin led on else when temp -gt 40 do pin led blink 1000 else pin led off",
              "off", "/sim temp 70", 1.3, "on", 1.1, "on", HOT, 1.2, "blink 1000", COLD, 1.3, "off"],
    "the actions go on": ["rule x when button do pin led on; sleep 1.5; pin led off",
                          "/sim button on", 0.2, "on", "/sim button off", 0.5, "on", 1.2, "off",
                          # again before the end: starts from the beginning
                          "/sim button on", 0.2, "/sim button off", 1, "/sim button on", 0.2, "/sim button off", 1, "on", 1, "off"],
    "every": ["rule x every 2 do pin led on; sleep 500ms; pin led off", 0.2, "on", 0.6, "off", 1.4, "on", 0.6, "off", 1.4, "on"],
    "when every, with full sleeps": ["rule x every 2 do pin led on; sleep 0.5; pin led off; sleep 1.5", 0.2, "on", 0.6, "off", 1.4, "on", 0.6, "off", 1.4, "on"],
    "when after": ["rule x after 1 do pin led on", 0.3, "off", 1, "on", "idle"],
    "after": ["rule x after 1.5s do pin led on", "! pin led on", 0.1, "on", "! pin led off", 0.1, "off", 1.6, "on", "idle"],
    "after, with steps": ["rule x after 1 do pin led on; sleep 1; pin led off; notify all is done", 1.3, "on", 1.1, "off", "idle",
                          "notify: all is done"],
    "stop in between": ["rule x after 0.2 do pin led on; sleep 30; pin led off", 0.5, "on", "! rm x", 0.1, "off", "idle"],
    "a value that gets lost": ["rule x when level -lt 100 do pin led on else pin led off", 0.3, "on", "! rm read_level", 0.2, "off",
                               "! input level pin_get button", 0.3, "on"],
    "at": ["rule x at 07:00 do pin led on; sleep 1; pin led off", "waits", ZONE, "waits", at("2026-12-30 06:59:58"), 0.2, "off", 2, "on", 1.2, "off",
           at("2026-12-31 06:59:59"), 1.3, "on"],
    "at, days": ["rule x at 7:00, 19:30 mon-wed,sat do pin led toggle", ZONE, at("2026-12-30 19:29:59"), 1.3, "on",  # a Wednesday
                 at("2026-12-31 06:59:59"), 1.3, "on", at("2027-01-01 19:29:59"), 1.3, "on", at("2027-01-02 06:59:59"), 1.3, "off"],
    "at, not in the same minute": ["rule y after 9h do pin led off", ZONE, at("2026-12-30 07:00:10"), "! rule x at 07:00 do pin led on", 0.5, "off"],
    "at, once": ["rule x at 07:00 once do pin led on; sleep 1; pin led off", ZONE, at("2026-12-30 06:59:59"), 1.3, "on", 1.2, "off", "idle"],
    "clock": ["rule x when clock -ge 22:00 or clock -lt 06:00 do pin led on else pin led off", ZONE, at("2026-12-30 21:59:59"), 0.2, "off", 1.3, "on",
              at("2026-12-31 05:59:59"), 0.2, "on", 1.3, "off"],
    "clock and a pin": ["rule x when clock -ge 18:00 and button on do pin led on; sleep 1; pin led off", ZONE, "/sim button on", at("2026-12-30 17:00:00"),
                        0.3, "off", at("2026-12-30 18:30:00"), 0.3, "on"],
    "analog": ["rule x when analog0 -gt 2000 do pin led on else when analog0 -lt 1500 do pin led off", "/sim analog0 1000", 0.4, "off",
               "/sim analog0 2100", 0.4, "on", "/sim analog0 1700", 0.4, "on", "/sim analog0 1400", 0.4, "off"],
    "toggle": ["rule x when button do pin led toggle", "off", "/sim button on", 0.1, "on", 0.3, "on", "/sim button off", 0.1, "on",
               "/sim button on", 0.1, "off", "/sim button off", 0.1, "off"],
    "two rules for one pin": ["rule x when button do pin led on", "! rule y when temp -gt 40 do pin led off", "/sim button on", 0.1, "on",
                              HOT, 1.3, "off", "/sim button off", 0.1, "/sim button on", 0.1, "on"],
    "call": ["rule x when button do call i2c_write 0x50 0x30 7 1; pin led on; call i2c_read 0x51 0 1; pin led off", "! i2c write 50 30 0",
             "/sim button on", 0.2, "on", "! i2c read 50 30", "log: 07\ndecimal: 7"],
}
SETUP = {"a value that gets lost": ["! input level pin_get button"]}

ERRORS = {
    "rule x when": "there is no input ''", "rule x when temp": "after temp, '' must be -gt", "rule x when temp do pin led on": "after temp, 'do' must be -gt", "rule x when temp -gt": "'' must be a whole number",
    "rule x when temp -gt 4x do pin led on": "'4x' must be a whole number", "rule x when hum -gt 4 do pin led on": "there is no input 'hum', only temp analog0 clock led",
    "rule x when temp -gt 4 pin led on": "'pin' comes where do", "rule x when temp -gt 4 for x do pin led on": "'x' must be a time for for",
    "rule x when temp -gt 4 do pin lamp on": "there is no pin 'lamp'", "rule x when temp -gt 4 do pin button on": "button is an input",
    "rule x when temp -gt 4 do pin led maybe": "'maybe' must be on, off, toggle or blink", "rule x when temp -gt 4 do pin led blink 5": "at least 20",
    "rule x when temp -gt 4 do i2c scan": "'i2c' is not possible here. The actions are pin PIN on|off|toggle", "rule x when temp -gt 4 do": "'' is not possible",
    "rule x when temp -gt 4 do pin led on pin led off": "'pin' is not expected there", "rule x when temp -gt 4 do notify": "notify needs a text",
    "rule x when temp -gt 4 do pin led on until temp -lt 2 do pin led off else pin led on": "'else' is not expected",
    "rule x every 2 do pin led on; sleep 2.1": "at least as long as all sleep", "rule x every 0 do pin led on": "at least 10ms", "rule x every do pin led on": "'do' must be a time",
    "rule x after 8000000 do pin led on": "must be a time", "rule x after 5 do sleep 99999999999": "must be a time for sleep",
    "rule x when " + "temp -gt 1 and " * 13 + "temp -gt 1 do pin led on": "more than 12 comparisons",
    "rule x when temp -gt 4 do " + "notify " + "x" * 100: "longer than",
    "rule x when " + "temp -gt 1 do pin led on else when " * 6 + "temp -gt 1 do pin led on": "more than 6 cases",
    "rule when temp -gt 4 do pin led on": "the name is missing before 'when'", "rule led on temp -gt 45 off temp -lt 42": "After it comes when",
    "rule x": "After it comes when CONDITION", "rule a.b every 1 do pin led on": "may only have letters", "rule " + "x" * 32 + " every 1 do pin led on": "1 to 31",
    "rule x at": "'' must be a time of the day", "rule x at 7 do pin led on": "'7' must be a time", "rule x at 24:00 do pin led on": "'24:00' must be",
    "rule x at 07:00,08:00 once do pin led on": "once needs a single time", "rule x at 07:00 foo do pin led on": "'foo' comes where do", "rule x at 07:00 1:00 2:00 3:00 4:00 do pin led on": "more than 4 times",
    "rule x every 1 do when temp -gt 30 do pin led on": "a rule with when is checked all the time",
    "rule x every 1 do call": "call needs the name", "rule x every 1 do call nope": "there is no 'nope' to call", "rule x every 1 do call i2c_read 1": "needs 3 numbers",
    "rule x every 1 do call i2c_read a 1 2": "'a' is not a number", "rule x every 1 do call pin_get led; call pin_get led; call pin_get led": "more than 2 call",
}


def start():
    board = Board(sys.argv[1])
    board.wait(r"type /help for help\n")
    board.wait(r"> ")
    board.say("/model x")
    return board


def led(board):
    while True:
        m = re.search(r"pin led \(GPIO8\): (\w+)", board.say("! status")[0])
        if m:  # not if a notification came in between
            return m[1]


def scenario(name):
    board = start()
    try:
        command, *steps = SCENARIOS[name]
        for line in SETUP.get(name, []):
            board.say(line)
        out = board.say("! " + command)[0]
        assert re.search(r"ok: [xy] is ", out), out
        for i, step in enumerate(steps):
            where = f"{command}\nstep {i} {step!r} of {steps}"
            if isinstance(step, (int, float)):
                time.sleep(step)
            elif step in ("on", "off"):
                assert led(board) == step, where
            elif step == "waits":
                board.say("! sleep 0.1")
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
        assert "ok: a is active" in board.say("! rule a when temp -gt 4 do pin led on")[0]
        assert "ok: a is active" in board.say("! rule a every 5 do pin led on; sleep 1; pin led off")[0]
        out = board.say("/status")[0]
        assert "\nactive: rule a every 5 do pin led on; sleep 1; pin led off" in out and "temp -gt 4" not in out, out
        listed = board.say("! rule")[0]
        assert "active: rule a every 5 do pin led on; sleep 1; pin led off" in listed and "temp:" not in listed, listed
        assert "there is no rule or program 'b', only a" in board.say("! rm b")[0]
        assert "ok: rule a is deleted, its pins are off" in board.say("! rm a")[0]
        # Names of several words, and the word rule after save and rm
        assert "ok: light_on is waiting" in board.say("! rule light on after 2h do notify x")[0]
        assert "ok: light_on is waiting" in board.say("! rule \"light on\" after 2h do notify x")[0]
        assert "active: rule light_on after 2h do notify x" in board.say("/status")[0]
        assert "light_on happens only once" in board.say("! save rule light_on")[0] and "ok: rule light_on is deleted" in board.say("! rm rule light_on")[0]
        # Hints
        assert "Rule a switches" not in board.say("! rule b after 2h do notify x")[0]
        assert "Rule c switches" not in board.say("! rule c every 5 do pin led on")[0]
        out = board.say("! rule d after 100 do pin led off")[0]
        assert "Rule c switches the same pin" in out and "It ends when" not in out, out
        for name in "bcd":
            board.say(f"! rm {name}")
        # pins with confirm, once for all actions
        out = board.say("! rule p when temp -gt 80 do pin water_pump on; sleep 1; pin water_pump off", user=["n"])[0]
        assert "About to use water_pump" in out and "no rules are active" in board.say("/status")[0], out
        # blink is a rule that ends when the pin is switched
        assert "ok: led_blink is active, led toggles every 100 ms" in board.say("! pin led blink 100")[0]
        assert "active: pin led blink 100" in board.say("/status")[0] and "ok: led is on" in board.say("! pin led on")[0]
        assert "no rules are active" in board.say("/status")[0] and "ok: led is off" in board.say("! pin led toggle")[0]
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
        # Notifications, now with the time
        board.say("! rule warm when temp -gt 20 do notify it's warm; notify \"second text\"")
        board.wait(r"\[notify\] 07:05 warm: second text\n> ")
        assert "[notify] 07:05 warm: it's warm" in board.log, board.log[-500:]
        text = board.say("hello", [reply("hello")])[1][0]["messages"][-1]["content"]
        assert "new: warm notified the user: second text, 1 times" in text, text
        # save, with everything that it needs
        assert "happens only once" in board.say("! rule c after 100 do pin led on")[0] + board.say("! save c")[0]
        board.say("! rm c")
        assert "happens only once" in board.say("! rule c at 07:00 once do pin led on")[0] + board.say("! save c")[0]
        board.say("! rm c")
        board.say("! input level pin_get button")
        board.say("! rule low when level -lt 100 do pin led on")
        assert "ok: low is saved, it is still there after a restart" in board.say("! save low")[0]
        out = board.say("/status")[0]
        assert "active: rule low when level -lt 100 do pin led on (saved)" in out and "active: input level pin_get button (saved)" in out, out
        assert "notify it's warm; notify \"second text\"" in out, out
        board.say("! rule low when level -lt 50 do pin led on")
        assert "-lt 50 do pin led on (an older version is saved)" in board.say("/status")[0]
        assert "there is no rule or program 'nope', only warm read_level low" in board.say("! save nope")[0]
        board.say("! rm low")
        assert "rule low" not in board.say("/status")[0]
        # Too many
        for i in range(10):
            board.say(f"! rule r{i} every 1 do call pin_get led" if i < 7 else f"! rule r{i} every 1 do pin led off")
        assert "too many rules or programs" in board.say("! rule more every 1 do call pin_get led")[0]
        assert "ok: r1 is active" in board.say("! rule r1 every 2 do call pin_get led")[0]
        assert "too many rules" in board.say("! rule more every 1 do pin led on")[0]
    finally:
        board.proc.kill()
    return "errors, status, notifications, save"


def main():
    failed = 0
    with ThreadPoolExecutor(8) as pool:
        jobs = [pool.submit(errors)] + [pool.submit(scenario, name) for name in SCENARIOS]
        for job in jobs:
            try:
                print(f"[PASS] {job.result()}", flush=True)
            except (AssertionError, TypeError) as e:
                failed += 1
                print(f"[FAIL] {str(e)[:900]}", flush=True)
    print("RULE TEST FAILED" if failed else "RULE TEST PASSED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
