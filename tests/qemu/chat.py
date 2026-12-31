#!/usr/bin/env python3
"""Chats with the firmware in QEMU while playing the LLM with scripted answers.

Only what this firmware does: not Zephyr's own commands, and not the exact words of messages. Rules are in rules.py, running
functions in app/src/selftest.c.
"""

import json
import re
import sys
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

from board import CANCEL, Board, call, check_numbers, reply


def outputs(request):
    """The results of the last calls. Every call must have one."""
    messages = request["messages"]
    last = max(i for i, m in enumerate(messages) if "tool_calls" in m)
    ids = [c["id"] for c in messages[last]["tool_calls"]]
    results = messages[last + 1:last + 1 + len(ids)]
    assert [m["role"] for m in results] == ["tool"] * len(ids), results
    assert [m["tool_call_id"] for m in results] == ids, results
    return [m["content"] for m in results]


def load(function):
    return f"function load <<EOF\n{function}\nEOF"


COUNTER = ".func count\nlw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret"
BAD = ".func count\nlw t0, ctx.nope\nret"
# Uses the functions read_i2c0 and write_i2c0
EEPROM = """.func write_eeprom
# write 3 bytes from register 4 on
li a0, 0x50
li a1, 4
li a2, 0x923456
li a3, 3
call write_i2c0
bnez a0, bad
# read them again
li a0, 0x50
li a2, 3
call read_i2c0
li t0, 0x923456
bne a0, t0, bad
# nobody has this address
li t1, -1
li a0, 0x51
call read_i2c0
bne a0, t1, bad
li a0, 0x51
call write_i2c0
bne a0, t1, bad
# too many bytes
li a0, 0x50
li a2, 4
call read_i2c0
bne a0, t1, bad
# only the last two
li a0, 0x50
li a1, 5
li a2, 2
call read_i2c0
ret
bad:
fail 1"""


def start(b):
    b.wait(r"type /help for help\n")
    b.wait(r"> ")
    b.say("/model qwen3:4b")


def notifications(b):
    start(b)
    # Notifications: shown at once, above the line that is being typed, and told to the LLM once
    out, req = b.say("tell me", [call("rule create warm when temp.die_temp -gt 20 for 1 do notify it is warm"), reply("fine")])
    assert outputs(req[1])[0].startswith("ok: warm is active, also after a restart"), req[1]
    b.send("turn on")
    b.wait(r"\[notify\] warm: it is warm\n> turn on")
    messages = b.say(" the LED", [reply("fine")])[1][0]["messages"]
    assert re.search(r"\nnew: warm notified the user: it is warm, 1 times, the last \d+ s ago\]\n\nturn on the LED$", messages[-1]["content"]), messages[-1]
    time.sleep(1.5)  # still true: not again
    assert b.say("howdy", [reply("howdy")])[1][0]["messages"][-1]["content"].count("new:") == 0 and b.log.count("[notify]") == 1
    b.say("! rule rm warm")
    # A function that reports all the time does not flood the screen
    b.say("/clear")
    b.say("! function manual")
    before = b.log.count("[notify]")
    b.say("keep talking", [call(load(".func noisy\nlw a0, ctx.s0\naddi a0, a0, 1\nsw a0, ctx.s0\ncall notify_user\nret") + "\nrule create noisy every 10ms do call noisy"),
                    call(load(".func broken\nfail 7") + "\nrule create broken every 100ms do call broken"), reply("fine")])
    b.wait(r"\[notify\] broken kept failing and was stopped \(error code 7\)\n> ")
    time.sleep(1)
    content = b.say("what happened", [reply("fine")])[1][0]["messages"][-1]["content"]
    assert "\nnew: broken was stopped after failures, last code 7, 1 times" in content and "active: rule create broken every 100ms do call broken. It was stopped after failures, last code 7" in content, content
    assert int(re.search(r"new: noisy notified the user: \d+, (\d+) times", content)[1]) > 50, content
    assert b.log.count("[notify] noisy") == 1 and b.log.count("[notify]") == before + 2, b.log[-800:]
    b.say("! rule rm noisy")
    b.say("! function rm noisy")
    b.say("! rule rm broken")
    b.say("! function rm broken")
    # Nothing old after its end
    time.sleep(8)
    assert b.log.count("[notify] noisy") == 1 and "[notify]" not in b.say("/status")[0], b.log[-800:]
    yield "notifications"


def failures(b):
    start(b)
    # Failures must not leave half a turn behind
    b.say("/clear")  # so that no old turns are dropped while counting
    before = len(b.say("howdy", [reply("howdy")])[1][0]["messages"])
    out, _ = b.say("this fails", ["", reply("howdy")])
    assert "Connection lost" in out and "again in 2 s (1/3)" in out and "howdy" in out, out
    before += 2
    assert "3/3" in b.say("this fails", ["", "", "", ""])[0]
    out, _ = b.say("this fails", [CANCEL])
    assert "Cancelled. Nothing was done" in out, out
    assert "Cannot understand" in b.say("this fails", ['{"error":"x"}'])[0]
    assert "Cannot understand" in b.say("this fails", ["<html>"])[0]
    assert "too long" in b.say("this fails", [reply("x" * 45000)])[0]
    out, req = b.say("this fails", [reply(""), reply("")])
    assert out.count("gave no answer") == 2 and "try again in other words" in out, out
    assert "was empty" in req[1]["messages"][-1]["content"]
    # A cut off answer: not even its complete calls are executed
    cut_off = call("led on leds 0", "function load <<EOF\n.fu", reason="length")
    out, req = b.say("this fails", [cut_off, cut_off])
    assert "cut off because" in out and "turning on" not in out and "cut off" in req[1]["messages"][-1]["content"], out
    assert "led (GPIO8): off" in b.say("/status")[0]
    b.say("this fails", [call("nope"), "{}"])
    out, req = b.say("howdy", [reply("<think>hmm\n</think>\n\nAll done")])
    assert "hmm" not in out and "All done" in out
    assert len(req[0]["messages"]) == before + 2, "failed turns must be dropped"
    # Limit of rounds: a report without tools, or stop
    status = call("status")
    out, req = b.say("keep trying", [status] * 19 + [reply("It is not finished")])
    assert "last step" in req[-1]["messages"][-1]["content"] and "It is not finished" in out, out
    b.say("/clear")
    out, _ = b.say("keep trying", [status] * 19 + [call("led on leds 0")])
    assert "not finished after 20 tries" in out and "turning on" not in out and "What was done before still applies" in out, out
    # What was done is remembered, although the turn failed
    b.say("/clear")
    out, _ = b.say("turn on the LED", [call("led on leds 0"), CANCEL])
    assert "Cancelled. What was done before still applies" in out, out
    messages = b.say("what did you do", [reply("turn on the LED")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "tool", "assistant", "user"]
    assert messages[3]["content"] == "leds: turning on LED 0"
    assert messages[4]["content"].startswith("(Stopped here"), messages[4]
    b.say("turn off the LED", [call("led off leds 0"), reply("fine")])
    yield "failures, reasoning text, round limit"


def conversation(b):
    b.wait(r"type /help for help\n")
    b.wait(r"> ")

    # The list of FLM is long and includes models that are not downloaded
    models = json.dumps({"data": [{"id": f"m{i}", "installed": i % 50 == 0, "x": "y" * 250}
                                  for i in range(100)]})
    out, req = b.say("hello", [models])
    assert "  m0\n  m50\n" in out and "m1\n" not in out and "Choose one with /model" in out, out
    assert req == ["/models"]
    b.say("/model qwen3:4b")
    out, req = b.say("hello", [reply("Hello! What do you need?")])
    assert "Hello! What do you need?\n(Nothing was done)" in out, out
    body = req[0]
    assert body["model"] == "qwen3:4b" and body["stream"] is False
    assert [m["role"] for m in body["messages"]] == ["system", "user"]
    assert body["messages"][1]["content"].startswith("[temp.die_temp: 25 degrees C\n")
    assert body["messages"][1]["content"].endswith("off\nno rules are active]\n\nhello")
    # The marks in system.txt are filled in
    assert not re.search(r"\{(board|hardware|memory|rules|functions)\b", body["messages"][0]["content"]), body["messages"][0]
    system = body["messages"][0]["content"]
    check_numbers(system)
    # What is in the devicetree
    for name, words in {"led": "On-board LED.*GPIO8.*led on leds 0", "water_pump": 'Pump for the "tank".*GPIO5.*led on leds 1', "button": "Only for conditions.*GPIO9",
                        "temp": "temp.die_temp in degrees C", "co2": "does not answer", "i2c0": "Not for conditions.*i2c scan i2c0.*read_i2c0, write_i2c0, read_i2c0_direct", "clock": "18:30"}.items():
        assert re.search(rf"\n- {name}: .*{words}", system), (name, system)
    tool = body["tools"][0]["function"]
    assert tool["name"] == "shell" and tool["parameters"]["required"] == ["command"], tool
    # The manual is only sent on request
    assert "function load <<EOF" in tool["description"] and "t0-t6" not in json.dumps(body), body
    yield "request format, model selection"

    # One-time action, with and without a text
    out, req = b.say("turn on the LED", [call("led on leds 0", text="fine"), reply("It shines now")])
    assert outputs(req[1]) == ["leds: turning on LED 0"] and "fine\n  $ led on leds 0\n  leds: turning on LED 0\n" in out, out
    assert "It shines now" in out and "Nothing was done" not in out
    assert [m["role"] for m in req[1]["messages"]][-3:] == ["user", "assistant", "tool"]
    assert req[1]["messages"][-2]["content"] == "fine", req[1]
    assert "pin led (GPIO8): on" in b.say("/status")[0]
    # A command that only reads is something, one that fails is not
    assert "Nothing was done" not in b.say("which rules", [call("rule list"), reply("none")])[0]
    assert "(Nothing was done)" in b.say("which rules", [call("rules"), reply("none"), reply("none")])[0]
    # Text is not executed
    out, _ = b.say("how do I turn it off", [reply("Use:\n$ led off leds 0")])
    assert "Nothing was done" in out and "pin led (GPIO8): on" in b.say("/status")[0], out
    out, req = b.say("turn off the LED", [reply("$ led off leds 0"), call("led off leds 0"), reply("fine")])
    assert "Call the tool" in req[1]["messages"][-1]["content"] and "only wrote the command" in out, out
    # But if it is still only the command after this was explained, it is run as if it were a call
    b.say("! led on leds 0")
    out, req = b.say("again", [reply("rule off on after 2h do notify a \"b\" \\c"), reply("$ rule off on after 2h do notify a \"b\" \\c"), reply("fine")])
    assert outputs(req[2])[0].startswith("ok: off_on is waiting") and "The board was not" not in out, req[2]["messages"][-2:]
    made = req[2]["messages"][-2]["tool_calls"][0]
    assert json.loads(made["function"]["arguments"])["command"].endswith("notify a \"b\" \\c") and req[2]["messages"][-1]["tool_call_id"] == made["id"], made
    b.say("! rule rm off_on")
    b.say("turn on the LED", [call("led on leds 0"), reply("fine")])
    b.say("turn off the LED", [call("led off leds 0"), reply("fine")])
    assert "pin led (GPIO8): off" in b.say("/status")[0]
    yield "led"

    # Commands that nothing in this firmware knows: device with a text in tests/qemu/llm_help, kernel without one
    out, req = b.say("devices", [call("device list", "kernel uptime"), reply("fine")])
    description = req[0]["tools"][0]["function"]["description"]
    assert "\ndevice - " in description and "\nTest text: \"100%\" \\ $\n" in description and "\nkernel - " in description, description
    r = outputs(req[1])
    assert "READY" in r[0] and "Uptime: " in r[1], r
    # The text is also added to the help and to errors of Zephyr, but not to our own, which explain themselves
    for c, text in {"led": True, "led on leds 7": True, "rule": True, "rule create x when": False}.items():
        assert b.say(f"! {c}")[0].endswith("\nTest text of " + c.split()[0]) == text, c
    yield "commands of Zephyr"

    cases = {
        "ls -la": "error: 'ls -la'", "": "error: ", "help": "", "status  # look": "temp.die_temp: 25", "led off leds 0": "leds: turning off",
        "led on nope 0": "error: ", "memory": "memory - ", "memory x": "error: ", "memory create": "error: ", "function": "function - ",
        "function rm": "error: ", "function list": "", "rule": "rule - ", "rule create -h": "create - ", "rule manual": "", "rule create x when": "error: ",
    }
    out, req = b.say("try this", [call(*cases), reply("fine"), reply("fine")])  # reminded once, as the last one failed
    for (c, e), x in zip(cases.items(), outputs(req[1]), strict=True):
        assert x.startswith(e) and x.startswith("error") == e.startswith("error"), (c, e, x)
    # Several lines in one call, up to the first error
    out, req = b.say("try this", [call("# off\n$ led on leds 0\nled off leds 0\n", "led on leds 0\nls\nstatus"), reply("fine"), reply("fine")])
    r = outputs(req[1])
    assert r[0] == "leds: turning on LED 0\nleds: turning off LED 0", r
    assert r[1].startswith("leds: turning on LED 0\nerror: 'ls'") and "not run" in r[1] and "temp.die_temp" not in r[1], r
    b.say("! led off leds 0")
    # Arguments that are not usable
    odd = json.loads(call("a", "b", "c"))
    for c, arguments in zip(odd["choices"][0]["message"]["tool_calls"], ["{", '{"cmd":"status"}', {"command": "status"}]):
        c["function"]["arguments"] = arguments
    out, req = b.say("try this", [json.dumps(odd), reply("fine")])
    r = outputs(req[1])
    assert "missing" in r[0] and "missing" in r[1] and "temp.die_temp: 25" in r[2], r
    yield "all commands"

    # Commands of the user: without the LLM, which sees them in the next message
    b.say("/clear")
    assert "leds: turning on LED 0" in b.say("!led on leds 0")[0] and "leds: turning off LED 0" in b.say("\uff01 led off leds 0")[0]
    assert "error: " in b.say("!")[0]
    messages = b.say("what did I do", [reply("fine")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system"] + ["user"] * 4, messages
    assert messages[1]["content"] == "(I ran this command myself)\n$ led on leds 0\nleds: turning on LED 0", messages[1]
    yield "commands of the user"

    # Analog inputs
    b.say("/sim analog0.voltage 1.234")
    time.sleep(0.3)
    mv = 1000 * float(re.search(r"analog0.voltage: ([\d.]+) V", b.say("/status")[0])[1])
    now = int(re.search(r"read_analog_mv returned (\d+)", b.say("! function call read_analog_mv 0")[0])[1])
    assert abs(mv - 1234) < 5 and abs(now - 1234) < 5, (mv, now)
    assert "read_analog_mv returned -1" in b.say("! function call read_analog_mv 1")[0]
    # Input pins: read by rules and functions, but never switched. More about rules in rules.py
    assert "pin button (GPIO9): off" in b.say("/status")[0]
    assert "read_pin returned 0" in b.say("! function call read_pin button")[0]
    assert "error: " in b.say("! function call measure_pulse_us button 1 20000")[0]
    b.say("! rule create blink after 0 do pin led blink 20")
    time.sleep(0.1)
    for level in (1, 0):
        us = int(re.search(r"returned (\d+)", b.say(f"! function call measure_pulse_us led {level} 90000")[0])[1])
        assert 15000 < us < 25000, us
    b.say("! rule rm blink")
    b.say("! led off leds 0")
    yield "input pins"

    # Without the manual, nothing is loaded. The rest of the answer was
    # written without it as well.
    b.say("/clear")
    out, req = b.say("count", [call(load(COUNTER), load("mov r1")), reply("fine"), reply("fine")])
    assert "Not loaded yet" in outputs(req[1])[0] and outputs(req[1])[1].startswith("Not run"), req[1]
    b.say("/clear")
    out, req = b.say("explain", [call("function manual"), reply("It is loaded"), reply("fine")])
    assert "No function was loaded" in req[2]["messages"][-1]["content"] and "loaded no function" in out, out
    manual = outputs(req[1])[0]
    assert "\nset_pin(pin, on) - " in manual and "\nread_i2c0(address, reg, count) - " in manual, manual
    yield "assembly manual"

    # The error goes back to the LLM by itself. Loading alone runs nothing.
    out, req = b.say("count", [call(load(BAD)), call(load(COUNTER)), call("rule create count every 10ms do call count"), reply("It is finished")])
    assert 'error: line 2 "lw t0, ctx.nope"' in outputs(req[1])[0], req[1]
    assert outputs(req[2])[0].startswith("ok: function count is loaded"), req[2]
    assert outputs(req[3])[0].startswith("ok: count is active"), req[3]
    out = b.say("/status")[0]
    assert "active: rule create count every 10ms do call count\n" in out and "function count: saved" in out, out
    # A rule and a function with the same name are deleted one by one
    out = b.say("! function rm count")[0]
    assert "ok: function count" in out and "Rule count uses it" in out, out
    assert "ok: rule count" in b.say("! rule rm count")[0]
    assert "error: " in b.say("! function rm count")[0] and "error: " in b.say("! rule create count every 1 do call count")[0]
    # Nobody is asked, and the next command runs as well
    out, _ = b.say("count", [call(load(COUNTER), "led on leds 0"), reply("fine")])
    assert "ok: function count is loaded" in out and "led (GPIO8): on" in b.say("/status")[0], out
    b.say("! function rm count")
    b.say("! led off leds 0")
    yield "load, rm: correction, no questions"

    # The example of the manual must be valid. Unusual forms of the command
    example = manual.split("on a pin called led:\n")[1].split("\n\n")[0].strip()
    assert example.startswith(".func send_pulses") and example.endswith("ret"), example
    ok = "ok: function send_pulses is loaded"
    for text in (load(example), f"function load <<'END'\n{example}\n  END\n", f"function load <<EOF\n{example}",
                 f"function load <<EOF\n\n# hot\n{example}\nEOF\nstatus"):
        out, req = b.say("in a row", [call(text), reply("fine")])
        assert ok in outputs(req[1])[0], (text, req[1])
    out, req = b.say("replace", [call(f"function rm send_pulses\n{load(COUNTER)}\nrule create c every 1 do call count\nrule rm c\nfunction rm count"), reply("fine")])
    assert [o[:12] for o in outputs(req[1])[0].split("\n")] == ["ok: function", "ok: function", "ok: c is act", "ok: rule c i", "ok: function"], req[1]
    out, req = b.say("empty", [call("function load <<EOF\nEOF"), call("function load"), reply("fine"), reply("fine")])
    assert all("error: no function" in outputs(r)[0] for r in req[1:3]), req
    yield "unusual forms of load"

    # call: runs once and returns a result
    b.say("/clear")
    once = "function load <<EOF\n.func read\nli t0, 25\nadd t0, t0, a0\nli a0, led\nli a1, 1\ncall set_pin\nmv a0, t0\nret\nEOF"
    out, req = b.say("read", [call("function manual"), call(once + "\nfunction call read 0"), reply("25")])
    assert outputs(req[2])[0].endswith("\nok: read returned 25"), req[2]
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "no rules are active" in out and "function read: " in out, out
    assert "ok: read returned 30" in b.say("! function call read 5")[0] and "ok: read returned 50" in b.say("! function call read temp.die_temp")[0]
    assert "ok: read returned 33" in b.say("! function call read led")[0]
    for c in ("function call read", "function call read 1 2", "function call read x", "rule create x every 1 do call read", "rule create x when read -gt 5 do pin led on"):
        assert "error: " in b.say("! " + c)[0], c
    out, req = b.say("broken", [call("function load <<EOF\n.func x\nfail 7\nEOF\nfunction call x"), call("function load <<EOF\n.func read_i2c0\nret\nEOF"),
                                reply("fine"), reply("fine")])
    assert "error: x stopped with fail 7" in outputs(req[1])[0] and "error: read_i2c0" in outputs(req[2])[0], req[2]
    assert "error: co2.co2 has no value now" in b.say("! function call read co2.co2")[0]
    # Loops, and one without an end
    b.say("/clear")
    out, req = b.say("pulses", [call("function manual"), call(load(example) + "\nfunction call send_pulses 20\nfunction rm send_pulses"),
                                call(load(".func forever\na: j a") + "\nfunction call forever"), call("rule create forever every 10ms do call forever"), reply("fine")])
    assert "\nok: send_pulses returned 0\n" in outputs(req[2])[0], req[2]
    assert "error: forever was stopped" in outputs(req[3])[0], req[3]
    b.wait(r"\[notify\] forever kept failing and was stopped \(it ran too long\)\n> ")
    assert "forever was stopped" in b.say("howdy", [reply("howdy")])[1][0]["messages"][-1]["content"]
    b.say("! rule rm forever")
    b.say("! function rm forever")
    # Pins too
    out, req = b.say("pump", [call("function load <<EOF\n.func pump\nli a0, water_pump\nli a1, 1\ncall set_pin\nret\nEOF\nfunction call pump"), reply("fine")])
    assert "water_pump (GPIO5): on" in b.say("/status")[0], out
    b.say("! led off leds 1")
    for name in ("read", "x", "pump"):
        b.say(f"! function rm {name}")
    yield "call"

    # It may not be ready yet, so the same command may be tried again
    absent = call("i2c read i2c0 51 0 1")
    out, req = b.say("read", [absent, absent, absent, reply("fine"), reply("fine")])
    assert all(outputs(x)[0].startswith("error: Failed to read") for x in req[1:4]), req[-1]
    out, req = b.say("write", [call("function manual"), call(load(EEPROM) + "\nfunction call write_eeprom\nfunction rm write_eeprom"), reply("fine")])
    assert f"\nok: write_eeprom returned {0x3456}\n" in outputs(req[2])[0], req[2]
    yield "I2C"

    # The same functions as in assembly
    b.say("/clear")
    b.say("! i2c write i2c0 50 40 01 2c")
    for c, e in {"read_i2c0 0x50 0x40 2": "ok: read_i2c0 returned 300 (0x12c)", "read_i2c0 80 64 1": "ok: read_i2c0 returned 1 (0x1)",
                 "write_i2c0 0x50 0x40 -2 2": "ok: ", "read_i2c0 0x51 0 1": "error: ", "read_i2c0 0x50 0x40": "error: ", "read_i2c0 0x50 40h 1": "error: ",
                 "set_pin led 1": "error: "}.items():
        assert e in b.say(f"! function call {c}")[0], (c, e)
    assert "ff fe" in b.say("! i2c read i2c0 50 40 2")[0]
    assert "led (GPIO8): off" in b.say("/status")[0]
    yield "call: functions"

    # A function reads the "sensor", a rule uses its result
    sensor = (".func read_humidity\nli a0, 0x50\nli a1, 0x20\nli a2, 1\ncall read_i2c0\nbltz a0, bad\nret\nbad:\nfail 1")
    fan = "rule create fan when read_humidity -gt 70 do pin led on else when read_humidity -lt 60 do pin led off"
    b.say("! i2c write i2c0 50 20 41")
    out, req = b.say("fan", [call("function manual"), call(fan), call(load(sensor) + f"\nfunction call read_humidity\n{fan}"), reply("fine")])
    assert "error: " in outputs(req[2])[0], req[2]
    time.sleep(0.5)
    out = outputs(req[3])[0] + b.say("/status")[0]
    assert "ok: read_humidity returned 65\n" in out and f"\nactive: {fan}. Now read_humidity is 65\n" in out and "led (GPIO8): off" in out, out
    b.say("! i2c write i2c0 50 20 50")
    time.sleep(1.5)
    out = b.say("/status")[0]
    assert "read_humidity is 80" in out and "led (GPIO8): on" in out, out
    b.say("! rule rm fan")
    b.say("! function rm read_humidity")
    yield "functions as values"

    # The same mistake again: not tried, then stopped, but remembered for a hint of the user
    b.say("/clear")
    b.say("! function manual")
    out, req = b.say("count", [call(load(BAD)), call(load(BAD)), call(load(BAD), "led on leds 0")])
    assert "exactly the same" in outputs(req[2])[0] and "keeps coming back" in out, out
    assert "turning on" not in out and "Nothing was done" in out, out
    messages = b.say("use ctx.s0", [reply("fine")])[1][0]["messages"]
    assert "keeps coming back" in messages[-2]["content"] and "ctx.nope" in json.dumps(messages), messages
    # Not a mistake if another command succeeded in between
    out, req = b.say("stop it", [call("rule rm r"), call("rule create r every 1 do pin led off", "rule rm r"), reply("fine")])
    assert outputs(req[2])[1].startswith("ok: rule r is deleted"), req[2]
    # Announced, but not done: reminded, and again after the next command, but not twice in a row
    b.say("/clear")
    out, req = b.say("count", [call("function manual"), reply("It is loaded"), call(load(BAD)), reply("I corrected it"), call(load(COUNTER) + "\nrule create count every 10ms do call count"), reply("It is finished")])
    assert "loaded no function" in out and "did not try again" in out and "count is active" in outputs(req[5])[0], out
    b.say("! rule rm count")
    b.say("! function rm count")
    out, req = b.say("count", [call(load(BAD)), reply("I will correct the function"), call(load(COUNTER) + "\nrule create count every 10ms do call count"), reply("It is finished")])
    assert "last command failed" in req[2]["messages"][-1]["content"] and "count is active" in outputs(req[3])[0], req
    b.say("! rule rm count")
    b.say("! function rm count")
    out, req = b.say("count", [call(load(BAD)), reply("I will correct the function"), reply("It is not finished")])
    assert out.count("did not try again") == 1 and "It is not finished" in out and "Nothing was done" in out, out
    yield "repeated mistakes"

    # /debug shows only new messages, the reasoning and the untouched answer
    assert "Usage" in b.say("/debug")[0]
    b.say("/debug on")
    first = json.loads(call("led off leds 0", text="all right"))
    first["usage"] = {"prompt_tokens": 12, "completion_tokens": 34}
    first["choices"][0]["message"]["reasoning_content"] = "let me think"
    first = json.dumps(first)
    out, _ = b.say("turn off the LED", [first, reply("fine")])
    for part in ("--- sent ---\n[temp.die_temp: 25 degrees C\n", "]\n\nturn off the LED\n", "--- reasoning ---\nlet me think\n",
                 "--- answer ---\nall right\n--- commands ---\nled off leds 0\n", "12 tokens in, 34 tokens out, finish reason tool_calls",
                 "--- sent ---\nleds: turning off LED 0\n"):
        assert out.count(part) == 1, (part, out)
    b.say("/debug raw")
    out, _ = b.say("howdy", [reply("howdy")])
    sent = json.loads(re.search(r"--- sent ---\n(.*?)\n", out)[1])
    assert sent["messages"][0]["role"] == "system" and '--- received ---\n{"choices"' in out, out
    b.say("/debug off")
    assert "---" not in b.say("howdy", [reply("howdy")])[0]
    yield "/debug"

    # Editing: backspace over wide characters, arrow keys, Ctrl-C, CR LF
    line = "\u95dc\u71c8".encode() + b"\x7f\x7f" + "\u958bx".encode() + b"\x08\x1b[D\x1b[3~" + "\u71c8".encode()
    req = b.say(line, [reply("fine")])[1]
    assert req[0]["messages"][-1]["content"].endswith("]\n\n\u958b\u71c8"), req[0]["messages"][-1]
    b.send("do not send".encode() + b"\x03")
    b.wait(r"\^C\n> ")
    b.send(b"/clear\r\n")
    b.wait(r"Cleared\n> ")
    assert len(b.say("howdy", [reply("howdy")])[1][0]["messages"]) == 2
    yield "line editing, /clear"

    # The oldest turns are dropped when the memory is full
    count = 0
    for i in range(14):
        messages = b.say(f"sentence {i}", [reply(f"answer {i} " + "\u9577" * 700)])[1][0]["messages"]
        assert messages[1]["role"] == "user" and messages[-1]["content"].endswith(f"\nsentence {i}")
        count = len(messages)
    assert 6 < count < 28, count
    yield f"long conversation, {count} messages kept"

    # Functions that are kept. QEMU has no flash: that they are there after a restart must be tried on the board. Rules: see rules.py
    b.say("/clear")
    long = ".func long\nli t0, 1\n" + "sltiu t0, t0, -2048\n" * 120 + "ret"
    out, req = b.say("load", [call("function manual"), call(load(COUNTER) + "\nfunction save cout\nstatus"), call("function save count"), call(load(long)),
                              reply("fine"), reply("fine")])
    assert "error: there is no function 'cout'" in outputs(req[2])[0], req[2]
    assert outputs(req[3])[0].startswith("ok: function count is saved"), req[3]
    assert "error: " in outputs(req[4])[0], req[4]
    out = b.say("/status")[0]
    assert "function count: saved" in out and "no rules are active" in out, out
    b.say("/clear")
    b.say("again", [call("function manual"), call(load(COUNTER)), call(load(COUNTER.replace("1", "2"))), reply("fine")])
    assert "function count: an older version is saved" in b.say("/status")[0]
    # A rule saves its function as well, a test does not
    b.say("! rule test tick every 1 do call count")
    assert "function count: an older version is saved" in b.say("/status")[0]
    b.say("! rule create tick every 1 do call count")
    out = b.say("/status")[0]
    assert "function count: saved" in out and "do call count\n" in out, out
    b.say("! rule rm tick")
    b.say("! function rm count")

    # Rules go on with a new version of their function, without starting again
    give = lambda n: load(f".func give_number\nli a0, {n}\nret")
    b.say("/clear")
    b.say("rules", [call("function manual"), call(give(5) + "\nrule create big when give_number -gt 7 do pin led on else pin led off\n"
                    "rule test soon after 3 do call give_number; notify soon"), reply("fine")])
    time.sleep(1.5)
    assert "Now give_number is 5" in b.say("! rule list")[0]
    begin = time.time()
    _, req = b.say("fix it", [call(give(9)), reply("fine")])
    assert re.match("ok: .*give_number .*: big soon", outputs(req[1])[0]), req[1]
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "Now give_number is 9" in out and "pin led (GPIO8): on" in out and "function give_number: saved" in out, out
    b.wait(r"\[notify\] soon: soon\n> ")
    assert time.time() - begin < 2.5, "the delay began again"
    # Not with other numbers
    _, req = b.say("numbers", [call(load(".func give_number\naddi a0, a0, 1\nret")), reply("fine"), reply("fine")])
    assert "error: rule big uses give_number" in outputs(req[1])[0], req[1]
    pump = load(".func give_number\nli a0, water_pump\nli a1, 1\ncall set_pin\nli a0, 3\nret")
    b.say("pump", [call(pump), reply("fine")])
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "Now give_number is 3" in out and "pin led (GPIO8): off" in out and "water_pump (GPIO5): on" in out, out
    # The pins of the old version do not stay on
    b.say("fail", [call(load(".func give_number\nfail 3")), reply("fine")])
    assert "water_pump (GPIO5): off" in b.say("/status")[0]
    # A rule that was stopped goes on
    b.say("! rule create often every 10ms do call give_number")
    b.wait(r"often kept failing and was stopped \(error code 3\)\n> ")
    assert "It was stopped after failures" in b.say("! rule list")[0]
    b.say("fixed", [call(give(1)), reply("fine")])
    assert "stopped" not in b.say("! rule list")[0].replace("[notify]", "")
    b.say("! rule rm big")
    b.say("! rule rm often")
    b.say("! function rm give_number")
    out = b.say("/status")[0]
    assert "no rules are active" in out and "\nfunction" not in out, out
    yield "save"

    # What is remembered is part of every request, also after /clear
    b.say("/clear")
    _, req = b.say("remember this", [call("memory list", "memory rm nope"),
                            call("memory create x"), call('memory create "two words"'), call("memory create much " + "x" * 201),
                            call("memory create " + "n" * 16 + " x"),
                            call("memory create sht31 at 0x44, it's 2400 then \"direct_read\" 6",
                                 'memory create EE: "at 50"', "memory list"), reply("fine")])
    out = [o for r in req[1:] for o in outputs(r)]
    assert "error" not in out[0] and all(x.startswith("error: ") for x in out[1:6]), out
    assert out[6].endswith("sht31: at 0x44, it's 2400 then \"direct_read\" 6"), out
    assert out[7].startswith("ok: ") and out[8].endswith("6\nEE: at 50"), out
    assert "sht31" not in req[0]["messages"][0]["content"]
    b.say("/clear")
    b.say("! memory create ee \u4f4d\u5740 50")
    system = b.say("howdy", [reply("howdy")])[1][0]["messages"][0]["content"]
    assert "- ee: \u4f4d\u5740 50\n" in system and "EE" not in system and "- sht31: at 0x44" in system, system
    # The oldest is forgotten; remembering it again makes it new
    for i in range(6):
        assert "forgotten" not in b.say(f"! memory create n{i} x{i}")[0]
    assert "forgotten" not in b.say("! memory create SHT31 y")[0]
    assert "forgotten. Tell the user: ee: \u4f4d\u5740 50" in b.say("! memory create n6 x")[0]
    assert "n0: x0" in b.say("! memory create n7 x")[0]
    assert "ok: forgot n3" in b.say("! memory rm n3")[0]
    assert "forgotten" not in b.say("! memory create n8 x")[0]
    out = b.say("! memory list")[0]
    assert re.findall(r"^(\w+): ", out, re.M) == ["SHT31", "n6", "n7", "n1", "n2", "n8", "n4", "n5"], out
    for name in ["sht31", "n1", "n2", "n4", "n5", "n6", "n7", "n8"]:
        assert f"ok: forgot {name}" in b.say(f"! memory rm {name}")[0]
    assert "nothing is remembered" in b.say("! memory list")[0]
    yield "memory"

    # One turn that does not fit: no call may be left without a result
    b.say("/clear")
    out, _ = b.say("too much", [call("led on leds 0"), call("function manual"), call(*["function manual"] * 12)])
    assert "does not fit" in out and "What was done before still applies" in out, out
    messages = b.say("howdy", [reply("howdy")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "user"], messages
    yield "a turn that is too long"


def run(test):
    """In a QEMU of its own. Returns what to print, and whether it passed."""
    board = Board(sys.argv[1])
    lines = []
    try:
        for name in test(board):
            lines.append(f"[PASS] {name}")
    except AssertionError as e:
        line = [f.lineno for f in traceback.extract_tb(e.__traceback__) if f.name == test.__name__][-1]
        return "\n".join(lines + [f"[FAIL] line {line}: {e}\n--- last output ---\n{board.log[-1500:]}"]), False
    finally:
        board.proc.kill()
    return "\n".join(lines), True


def main():
    passed = True
    # The last two mostly wait
    with ThreadPoolExecutor(3) as pool:
        for text, ok in pool.map(run, [conversation, notifications, failures]):
            print(text, flush=True)
            passed = passed and ok
    print("CHAT TEST PASSED" if passed else "CHAT TEST FAILED")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
