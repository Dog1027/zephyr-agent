#!/usr/bin/env python3
"""Chats with the firmware in QEMU while playing the LLM with scripted answers."""

import json
import re
import sys
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

from board import CANCEL, Board, call, reply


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
# Uses the functions read_i2c and write_i2c
EEPROM = """.func write_eeprom
# write 3 bytes from register 4 on
li a0, 0x50
li a1, 4
li a2, 0x923456
li a3, 3
call write_i2c
bnez a0, bad
# read them again
li a0, 0x50
li a2, 3
call read_i2c
li t0, 0x923456
bne a0, t0, bad
# nobody has this address
li t1, -1
li a0, 0x51
call read_i2c
bne a0, t1, bad
li a0, 0x51
call write_i2c
bne a0, t1, bad
# too many bytes
li a0, 0x50
li a2, 4
call read_i2c
bne a0, t1, bad
# only the last two
li a0, 0x50
li a1, 5
li a2, 2
call read_i2c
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
                    call(load(".func broken\nfail 7") + "\nrule create broken every 100ms do call broken"), reply("fine")], ["y", "y"])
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
    assert "Cancelled. The board was not changed" in out, out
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
    b.say("this fails", [call("status"), "{}"])
    out, req = b.say("howdy", [reply("<think>hmm\n</think>\n\nAll done")])
    assert "hmm" not in out and "All done" in out
    assert len(req[0]["messages"]) == before + 2, "failed turns must be dropped"
    # Limit of rounds: a report without tools, or stop
    status = call("status")
    out, req = b.say("keep trying", [status] * 19 + [reply("It is not finished")])
    assert "last step" in req[-1]["messages"][-1]["content"] and "It is not finished" in out, out
    b.say("/clear")
    out, _ = b.say("keep trying", [status] * 19 + [call("led on leds 0")])
    assert "not finished after 20 tries" in out and "turning on" not in out and "The board was not changed" in out, out
    # What was done is remembered, although the turn failed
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
    assert "Hello! What do you need?\n(This did not change the board)" in out, out
    body = req[0]
    assert body["model"] == "qwen3:4b" and body["stream"] is False
    assert [m["role"] for m in body["messages"]] == ["system", "user"]
    assert body["messages"][1]["content"].startswith("[temp.die_temp: 25 degrees C\n")
    assert body["messages"][1]["content"].endswith("off\nno rules are active]\n\nhello")
    assert "Never ask for permission to run a command" in body["messages"][0]["content"]
    # Pins from the devicetree
    for line in ("- led: On-board LED. For conditions and actions, on or off, GPIO8. Commands: led on leds 0, led off leds 0\n", "- button: Push button, on while it is pressed. Only for conditions, on or off, GPIO9. Command: gpio get gpio0 9\n",
                 '- water_pump: Pump for the "tank". For conditions and actions, on or off, GPIO5. Commands: led on leds 1, led off leds 1. '
                 "The firmware asks the user before switching it on\n"):
        assert line in body["messages"][0]["content"], line
    # The manual is only sent on request
    system = body["messages"][0]["content"]
    for line in ("- temp: chip temperature. Only for conditions, a number: temp.die_temp in degrees C\n",
                 "- co2: CO2 in the air of the room, higher when the air is bad. It does not answer now\n",
                 "- clock: time of the day. Only for conditions, for example 18:30\n"):
        assert line in system, system
    tool = body["tools"][0]["function"]
    assert tool["name"] == "shell" and tool["parameters"]["required"] == ["command"], tool
    assert ": function load <<EOF - " in tool["description"] and ": function manual - " in tool["description"], tool
    assert "t0-t6" not in json.dumps(body), body
    yield "request format, model selection"

    # One-time action, with and without a text
    out, req = b.say("turn on the LED", [call("led on leds 0", text="fine"), reply("It shines now")])
    assert outputs(req[1]) == ["leds: turning on LED 0"] and "fine\n  $ led on leds 0\n  leds: turning on LED 0\n" in out, out
    assert "It shines now" in out and "did not change" not in out
    assert [m["role"] for m in req[1]["messages"]][-3:] == ["user", "assistant", "tool"]
    assert req[1]["messages"][-2]["content"] == "fine", req[1]
    assert "pin led (GPIO8): on" in b.say("/status")[0]
    # A list is no change
    assert "did not change the board" in b.say("which rules", [call("rule list"), reply("none")])[0]
    # Text is not executed
    out, _ = b.say("how do I turn it off", [reply("Use:\n$ led off leds 0")])
    assert "did not change the board" in out and "pin led (GPIO8): on" in b.say("/status")[0], out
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

    # A pin with "confirm": the user is asked for each rule that uses it
    pump = "rule create pump after 0 do pin water_pump on"
    out, _ = b.say("pump water", [call(pump)], ["n"])
    assert "About to use water_pump (GPIO5)" in out and "water_pump (GPIO5): off" in b.say("/status")[0], out
    b.say("pump water", [call(pump), reply("fine")], ["y"])
    time.sleep(0.1)
    out = b.say("/status")[0]
    assert "water_pump (GPIO5): on" in out and "led (GPIO8): off" in out, out
    b.say("stop", [call("led off leds 1"), reply("fine")])
    assert "water_pump (GPIO5): off" in b.say("/status")[0]
    # The same for the command led, however it is written, but not for off
    b.say("! rule rm pump")
    for c in ("led on leds 1", "led  on  leds  0x1", "led on leds 01 # x", "led set_brightness leds 1 100"):
        out, _ = b.say(f"! {c}", user=["n"])
        assert "About to use water_pump (GPIO5)" in out and "The user refused" in out and "water_pump (GPIO5): off" in b.say("/status")[0], (c, out)
    # gpio: all pins, inputs only with get. 1 is on, although the LED is active low
    assert b.say("! gpio get gpio0 9")[0].endswith("\n0") and b.say("/sim button on") and b.say("! gpio get gpio0 9")[0].endswith("\n1")
    b.say("/sim button off")
    b.say("! gpio set gpio0 8 1")
    assert "led (GPIO8): on" in b.say("/status")[0] and b.say("! gpio get gpio0 8")[0].endswith("\n1")
    b.say("! gpio toggle gpio0 8")
    assert "led (GPIO8): off" in b.say("/status")[0]
    for c in ("gpio set gpio0 5 1", "gpio toggle gpio0 5", "gpio conf gpio0 0x5 o1"):
        out, _ = b.say(f"! {c}", user=["n"])
        assert "About to use water_pump" in out and "water_pump (GPIO5): off" in b.say("/status")[0], (c, out)
    b.say("! gpio set gpio0 5 0")
    for c, e in {"gpio get gpio0 3": "gpio gpio0 3 is not available, only gpio0 8, gpio0 5, gpio0 9", "gpio set gpio0 9 1": "button is an input, only gpio get",
                 "gpio conf gpio0 9 o": "button is an input", "gpio blink gpio0 8": "error: ", "gpio": "The pins are already", "gpio set gpio0 8": "wrong parameter count"}.items():
        out = b.say(f"! {c}")[0]
        assert e in out, (c, out)
    # Only what is in the node agent
    for c, e in {'led on "leds" 1': "without quotes", "led on le\\ds 1": "without quotes", "led on leds 2": "led leds 2 is not available, only leds 0, leds 1",
                 "led on gpio 0": "led gpio 0 is not available", "i2c scan i2c1": "error: i2c i2c1 is not available, only i2c0", "i2c read adc0 50 4 1": "only i2c0",
                 "led blink leds 2 5 -h": "not available"}.items():
        out = b.say(f"! {c}")[0]
        assert e in out and "turning" not in out, (c, out)
    out, req = b.say("pump water", [call("led on leds 1"), reply("fine")], ["y"])
    assert outputs(req[1]) == ["leds: turning on LED 1"] and "water_pump (GPIO5): on" in b.say("/status")[0], out
    b.say("! led off leds 1")
    assert "Usage: on" in b.say("! led on -h")[0] and "wrong parameter count" in b.say("! led on leds")[0]
    yield "pin that needs confirmation"

    cases = [
        ("ls -la", "error: 'ls -la' is not an available command, see help"), ("", "error: "),
        ("devmem 0", "error: "), ("man asm", "error: 'man asm' is not an available command, see help"), ("help led", "error: help: wrong parameter count"), ("memory -h", r"memory - [\s\S]*: memory create NAME TEXT - only"), ("led --help", "led - LED commands"), ("i2c read -h", "read - Read bytes"), ("helpx", "error: "),
        ("status", "temp.die_temp: 25 degrees C"), ("status  # look", "temp.die_temp: 25 degrees C"), ("help", r"You can try[\s\S]*\n  i2c +: I2C commands\n[\s\S]*\n  status +: sensors"),
        ("led on leds", "error: on: wrong parameter count\non - "), ("led on nope 0", "error: led nope 0 is not available, only leds 0, leds 1"),
        ("led on leds led", "error: led leds led is not available"), ('led off leds 0', "leds: turning off LED 0"),
        ("rule create hot when temp.die_temp -gt 45 do pin led on else when temp.die_temp -lt 42 do pin led off", "ok: hot is active"),
        ("rule led on temp.die_temp -gt 45 off temp.die_temp -lt 42", "error: NAME must be a single word. After it comes when CONDITION, every SECONDS, at HH:MM or after SECONDS, not 'on'"),
        ("led on leds 7", "error: led leds 7 is not available"), ("pin led toggle", "error: 'pin led toggle' is not an available command"),
        ("led blink leds 0 200", "error: leds: blinking LED 0"), ("led on leds -1", "error: negative numbers"),
        ("sleep 1", "error: 'sleep 1' is not an available command"), ("function rm hot", "error: hot is a rule, not a function. To delete it: rule rm hot"),
        ("rm hot", "error: 'rm hot' is not an available command, see help"), ("call read_analog_mv 0", "error: 'call read_analog_mv 0' is not an available command, see help"),
        ("led", r"led - LED commands\nSubcommands:[\s\S]*\nSwitches an output right now"), ("i2c", r"i2c - I2C commands\nSubcommands:\n  scan "), ("memory rm", "error: "),
        ("memory", "memory - what"), ("memory x", "error: x: command not found\nmemory - "), ("rule", "rule - what to do when\nSubcommands:\n  create  : rule create NAME when"), ("input", "error: 'input' is not an available command, see help"), ("function call", "error: "),
        ("function", "function - assembly functions\nSubcommands:"),
        ("function run x", "error: run: command not found\nfunction - "), ("function rm", "error: "), ("function list", "Of the firmware:\nread_pin(pin) - "),
        ("rule rm hot", "ok: rule hot is deleted, its pins are off"), ("rule create", "error: create: wrong parameter count\ncreate - rule create NAME"), ("rule rm", "error: rm: wrong parameter count\nrm - "), ("rule create -h", "create - rule create NAME"),
        ("rule rm -h", "rm - rule rm NAME"), ("memory create", "error: create: wrong parameter count\ncreate - memory create"), ("memory create --help", "create - memory create"),
        ("rule rm hot", "error: there is no rule 'hot', only"), ("rule create x when", "error: "), ("rule test x at", "error: "),
        ("rule manual", "CONDITION: INPUT -gt"), ("kill hot", "error: 'kill hot' is not an available command, see help"),
    ]
    for i in range(0, len(cases), 5):
        part = cases[i:i + 5]
        failed = "error: " in part[-1][1]  # then the LLM is reminded once
        out, req = b.say("try this", [call(*(c for c, _ in part))] + [reply("fine")] * (1 + failed))
        for (c, e), x in zip(part, outputs(req[1]), strict=True):
            assert x.startswith(e) or re.match(e, x), (c, e, x)
    out = b.say("! function manual")[0]
    assert "ASSEMBLY MANUAL" in out and "function call name" in out, out
    assert "temp.die_temp: 25 degrees C" in b.say("! status")[0] and "not an available command" in b.say("! ls")[0]
    # Several lines in one call, up to the first error
    out, req = b.say("try this", [call("# off\n$ led on leds 0\nled off leds 0\n", "led on leds 0\nls\nstatus", "help"), reply("fine")])
    r = outputs(req[1])
    assert r[0] == "leds: turning on LED 0\nleds: turning off LED 0" and r[2].startswith("You can try"), r
    assert r[1].startswith("leds: turning on LED 0\nerror: 'ls' is not") and r[1].endswith("(The lines after it were not run.)"), r
    b.say("! led off leds 0")
    # Arguments that are not usable
    odd = json.loads(call("a", "b", "c"))
    for c, arguments in zip(odd["choices"][0]["message"]["tool_calls"], ["{", '{"cmd":"status"}', {"command": "status"}]):
        c["function"]["arguments"] = arguments
    out, req = b.say("try this", [json.dumps(odd), reply("fine")])
    r = outputs(req[1])
    assert "command is missing" in r[0] and "command is missing" in r[1] and "temp.die_temp: 25" in r[2], r
    yield "all commands"

    # Commands of the user: without the LLM, which sees them in the next message
    b.say("/clear")
    assert "leds: turning on LED 0" in b.say("!led on leds 0")[0] and "leds: turning off LED 0" in b.say("\uff01 led off leds 0")[0]
    assert "not an available command" in b.say("!")[0]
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
    assert "button is an input and cannot be switched" in b.say("! rule create x every 1 do pin button on")[0]
    assert "ok: read_pin returned 0" in b.say("! function call read_pin button")[0]
    assert "error: measure_pulse_us returned -1" in b.say("! function call measure_pulse_us button 1 20000")[0]
    out = b.say("x", [call("function manual"), call("function load <<EOF\n.func f\nli a0, led\nli a1, 1\nli a2, 9\ncall measure_pulse_us\nret\nEOF"),
                      reply("no"), reply("no")])[0]
    assert "led is an output, this only measures. To send a pulse: call send_pulse_us" in out, out
    b.say("/clear")
    for c in ("every 1 do call read_pin led when temp.die_temp -gt 20 do pin led on", "every 1 do call read_pin led; when temp.die_temp -gt 20 do pin led on"):
        assert "Make two rules" in (out := b.say(f"! rule create x {c}")[0]) and out.endswith("rule create NAME2 when temp.die_temp -gt 20 do pin led on"), out
    assert "button is a pin, it is only on or off" in b.say("! rule create x when button -lt 20 do pin led on")[0]
    b.say("! rule create blink after 0 do pin led blink 20")
    time.sleep(0.1)
    for level in (1, 0):
        us = int(re.search(r"returned (\d+)", b.say(f"! function call measure_pulse_us led {level} 90000")[0])[1])
        assert 15000 < us < 25000, us
    b.say("! rule rm blink")
    b.say("! led off leds 0")
    yield "input pins"

    # Without the manual, nothing is loaded and nobody is asked. The rest of the answer was
    # written without it as well.
    b.say("/clear")
    out, req = b.say("count", [call(load(COUNTER), load("mov r1")), reply("fine"), reply("fine")])
    assert "Not loaded yet" in outputs(req[1])[0] and outputs(req[1])[1].startswith("Not run"), req[1]
    assert "send_pulses" not in out and "did not change the board" in out, out
    b.say("/clear")
    out, req = b.say("explain", [call("function manual"), reply("It is loaded"), reply("fine")])
    assert "No function was loaded" in req[2]["messages"][-1]["content"] and "loaded no function" in out, out
    manual = outputs(req[1])[0]
    assert "\nset_pin(pin, on) - " in manual and "\nread_i2c(address, reg, count) - " in manual, manual
    assert "ASSEMBLY MANUAL" in manual and "did not change the board" in out, req[1]
    yield "assembly manual"

    # The error goes back to the LLM without asking the user. Loading alone runs nothing.
    out, req = b.say("count", [call(load(BAD)), call(load(COUNTER)), call("rule create count every 10ms do call count"), reply("It is finished")], ["y"])
    assert 'line 2 "lw t0, ctx.nope": NAME: unknown name \'ctx.nope\'' in outputs(req[1])[0], req[1]
    assert outputs(req[2])[0].startswith("ok: function count is loaded, but not running. To run it once: function call count. To use its result in a condition: rule create NAME when count -lt"), req[2]
    assert outputs(req[3])[0].startswith("ok: count is active, also after a restart"), req[3]
    assert "--- function count ---\nControls: no pins\n" + COUNTER in out, out
    out = b.say("/status")[0]
    assert "active: rule create count every 10ms do call count\n" in out and "function count: saved" in out, out
    # A rule and a function with the same name are deleted one by one
    out = b.say("! function rm count")[0]
    assert "ok: function count is deleted\nRule count uses it, so it only goes on until the board restarts" in out, out
    assert "ok: rule count is deleted, its pins are off" in b.say("! rule rm count")[0]
    assert "there is no function 'count'" in b.say("! function rm count")[0]
    assert "there is no 'count' to call" in b.say("! rule create count every 1 do call count")[0]
    # Nothing after a refusal, not even another request
    out, _ = b.say("count", [call(load(COUNTER), "led on leds 0")], ["n"])
    assert "Cancelled. What should be different?" in out and "turning on" not in out and "did not change" not in out, out
    req = b.say("never mind", [reply("fine")])[1]
    assert [m["content"] for m in req[0]["messages"]][-4:-1] == [
        "The user refused.", "Not run, because of the result before.", "Cancelled. What should be different?"], req
    out = b.say("/status")[0]
    assert "no rules are active" in out and "led (GPIO8): off" in out and "\nfunction" not in out, out
    yield "load, rm: correction, permission, refusal"

    # The example of the manual must be valid. Unusual forms of the command
    example = manual.split("on a pin called led:\n")[1].split("\n\n")[0].strip()
    assert "nothing is loaded yet" in manual.split(example)[1], manual
    assert example.startswith(".func send_pulses") and example.endswith("ret"), example
    ok = "ok: function send_pulses is loaded"
    for text in (load(example), f"function load <<'END'\n{example}\n  END\n", f"function load <<EOF\n{example}",
                 f"function load <<EOF\n\n# hot\n{example}\nEOF\nstatus"):
        out, req = b.say("in a row", [call(text), reply("fine")], ["y"])
        assert ok in outputs(req[1])[0] and "Controls: led (GPIO8)" in out, (text, req[1])
    out, req = b.say("replace", [call(f"function rm send_pulses\n{load(COUNTER)}\nrule create c every 1 do call count\nrule rm c\nfunction rm count"), reply("fine")], ["y"])
    assert [o[:12] for o in outputs(req[1])[0].split("\n")] == ["ok: function", "ok: function", "ok: c is act", "ok: rule c i", "ok: function"], req[1]
    out, req = b.say("empty", [call("function load <<EOF\nEOF"), call("function load"), reply("fine"), reply("fine")])
    assert all("error: no function" in outputs(r)[0] for r in req[1:3]), req
    yield "unusual forms of load"

    # call: runs once and returns a result
    b.say("/clear")
    once = "function load <<EOF\n.func read\nli t0, 25\nadd t0, t0, a0\nli a0, led\nli a1, 1\ncall set_pin\nmv a0, t0\nret\nEOF"
    out, req = b.say("read", [call("function manual"), call(once + "\nfunction call read 0"), reply("25")], ["y"])
    assert outputs(req[2])[0].endswith("\nok: read returned 25"), req[2]
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "no rules are active" in out and "function read: not saved" in out, out
    assert "ok: read returned 30" in b.say("! function call read 5")[0] and "ok: read returned 50" in b.say("! function call read temp.die_temp")[0]
    assert "ok: read returned 33" in b.say("! function call read led")[0] and "'x' is not a number" in b.say("! function call read x")[0]
    for c in ("function call read", "function call read 1 2", "rule create x every 1 do call read", "rule create x when read -gt 5 do pin led on"):
        assert "error: read needs 1 numbers, but got" in b.say("! " + c)[0], c
    out, req = b.say("broken", [call("function load <<EOF\n.func x\nfail 7\nEOF\nfunction call x"), reply("fine"), reply("fine")], ["y"])
    assert outputs(req[1])[0].endswith("\nerror: x stopped with fail 7"), req[1]
    out, req = b.say("name", [call("function load <<EOF\n.func read_i2c\nret\nEOF"), call("function load <<EOF\n.func y\n.period 100\nret\nEOF"),
                              reply("fine"), reply("fine")])
    assert "read_i2c is a function of the firmware" in outputs(req[1])[0], req[1]
    assert "a function has no period, that is given in a rule: rule create y every 1 do call y" in outputs(req[2])[0], req[2]
    # Loops, and one without an end
    b.say("/clear")
    out, req = b.say("pulses", [call("function manual"), call(load(example) + "\nfunction call send_pulses 20\nfunction rm send_pulses"),
                                call(load(".func forever\na: j a") + "\nfunction call forever"), call("rule create forever every 10ms do call forever"), reply("fine")], ["y", "y"])
    assert "\nok: send_pulses returned 0\n" in outputs(req[2])[0], req[2]
    assert "forever was stopped because it ran longer than about 100 ms. Is there an endless loop?" in outputs(req[3])[0], req[3]
    b.wait(r"\[notify\] forever kept failing and was stopped \(it ran too long\)\n> ")
    assert "forever was stopped because it ran too long" in b.say("howdy", [reply("howdy")])[1][0]["messages"][-1]["content"]
    b.say("! rule rm forever")
    b.say("! function rm forever")
    # A pin with confirm: every time
    out, req = b.say("pump", [call("function load <<EOF\n.func pump\nli a0, water_pump\nli a1, 1\ncall set_pin\nret\nEOF\nfunction call pump"), reply("fine")], ["y", "y"])
    assert "About to use water_pump" in out and "water_pump (GPIO5): on" in b.say("/status")[0], out
    b.say("! function call pump", user=["n"])
    b.say("! rule create p every 1 do call pump", user=["n"])
    b.say("! led off leds 1")
    for name in ("read", "x", "pump"):
        b.say(f"! function rm {name}")
    yield "call"

    # The simulated EEPROM, first with commands and then with a function
    out, req = b.say("search", [call("i2c scan i2c0"), call(
        "i2c write i2c0 50 4 92 34 56\ni2c read i2c0 50 4 3", "i2c write i2c0 0x50 0x05\ni2c direct_read i2c0 50 2\ni2c read i2c0 50 6 1"),
        reply("fine")])
    assert "\n50: 50 -- " in outputs(req[1])[0] and outputs(req[1])[0].endswith("\n1 devices found on i2c0"), req[1]
    out = outputs(req[2])
    assert re.fullmatch(r"ok\n00000000: 92 34 56 .*", out[0]) and re.fullmatch(
        r"ok\n00000000: 34 56 .*\n00000000: 56 .*", out[1]), out
    # It may not be ready yet, so the same command may be tried again
    absent = call("i2c read i2c0 51 0 1")
    out, req = b.say("read", [absent, absent, absent, reply("fine"), reply("fine")])
    assert all(outputs(x)[0] == "error: Failed to read from device: 51" for x in req[1:4]), req[-1]
    negative = "error: negative numbers are not possible here"
    for c, e in {"i2c read": "error: ", "i2c read 50 0 1": "error: ", "i2c scan": "\nThe bus is i2c0.", "i2c -h": "\nThe bus is i2c0.",
                 "i2c read -h": "Example: i2c read i2c0 50 40 2 reads", "i2c speed i2c0 x y": "wrong parameter count",
                 "i2c read i2c0 50 0 -1": negative, "i2c read i2c0 50 0 \"-1\"": "error: ", "i2c direct_read i2c0 50 -1": negative}.items():
        out = b.say(f"! {c}")[0]
        assert e.lower() in out.lower(), (c, out)
    b.say("! i2c write_byte i2c0 50 48 85")
    assert b.say("! i2c read_byte i2c0 50 48")[0].endswith("Output: 0x85")
    many = " ".join(f"{i:02x}" for i in range(0x40, 0x48))
    assert many in b.say(f"! i2c write i2c0 50 40 {many}")[0] + b.say("! i2c read i2c0 50 40 8")[0]
    b.say("! i2c write i2c0 50 4 " + "0 " * 32)  # the longest one
    out, req = b.say("write", [call("function manual"), call(load(EEPROM) + "\nfunction call write_eeprom\nfunction rm write_eeprom"), reply("fine")], ["y"])
    assert f"\nok: write_eeprom returned {0x3456}\n" in outputs(req[2])[0], req[2]
    yield "I2C"

    # The same functions as in assembly
    b.say("/clear")
    b.say("! i2c write i2c0 50 40 01 2c")
    for c, e in {"read_i2c 0x50 0x40 2": "ok: read_i2c returned 300 (0x12c)", "read_i2c 80 64 1": "ok: read_i2c returned 1 (0x1)",
                 "write_i2c 0x50 0x40 -2 2": "ok: write_i2c returned 0 (0x0)", "read_pin led": "ok: read_pin returned 0 (0x0)",
                 "read_i2c 0x51 0 1": "error: read_i2c returned -1. read_i2c(address, reg, count) - ",
                 "read_i2c 0x50 0x40": "error: read_i2c needs 3 numbers", "read_i2c 0x50 40h 1": "error: '40h' is not a number",
                 "set_pin led 1": "error: there is no 'set_pin' to call, only and:\nread_pin(pin) - ", "notify 1": "error: there is no",
                 }.items():
        assert e in b.say(f"! function call {c}")[0], (c, e)
    assert "ff fe" in b.say("! i2c read i2c0 50 40 2")[0]
    assert "led (GPIO8): off" in b.say("/status")[0]
    yield "call: functions"

    # A function reads the "sensor", a rule uses its result
    sensor = (".func read_humidity\nli a0, 0x50\nli a1, 0x20\nli a2, 1\ncall read_i2c\nbltz a0, bad\nret\nbad:\nfail 1")
    fan = "rule create fan when read_humidity -gt 70 do pin led on else when read_humidity -lt 60 do pin led off"
    b.say("! i2c write i2c0 50 20 41")
    out, req = b.say("fan", [call("function manual"), call(fan), call(load(sensor) + f"\nfunction call read_humidity\n{fan}"), reply("fine")], ["y"])
    assert "no input 'read_humidity', only clock led water_pump button temp.die_temp analog0.voltage" in outputs(req[2])[0], req[2]
    time.sleep(0.5)
    out = outputs(req[3])[0] + b.say("/status")[0]
    assert "ok: read_humidity returned 65\n" in out and f"\nactive: {fan}. Now read_humidity is 65\n" in out and "led (GPIO8): off" in out, out
    b.say("! i2c write i2c0 50 20 50")
    time.sleep(1.5)
    out = b.say("/status")[0]
    assert "read_humidity is 80" in out and "led (GPIO8): on" in out, out
    b.say("! rule rm fan")
    b.say("! function rm read_humidity")
    out = b.say("x", [call("function manual"), call(load(".func x\nli t0, 1\nsw t0, ctx.cm\nret")), reply("no"), reply("no")])[0]
    assert "unknown name 'ctx.cm'. The result is what is in a0 at ret" in out, out
    yield "functions as values"

    # The same mistake again: not tried, then stopped, but remembered for a hint of the user
    b.say("/clear")
    b.say("! function manual")
    out, req = b.say("count", [call(load(BAD)), call(load(BAD)), call(load(BAD), "led on leds 0")])
    assert "exactly the same" in outputs(req[2])[0] and "keeps coming back" in out, out
    assert "turning on" not in out and "did not change the board" in out, out
    messages = b.say("use ctx.s0", [reply("fine")])[1][0]["messages"]
    assert "keeps coming back" in messages[-2]["content"] and "ctx.nope" in json.dumps(messages), messages
    # Not a mistake if something changed in between
    out, req = b.say("stop it", [call("rule rm r"), call("rule create r every 1 do pin led off", "rule rm r"), reply("fine")])
    assert outputs(req[2])[1].startswith("ok: rule r is deleted"), req[2]
    # Announced, but not done: reminded, and again after the next command, but not twice in a row
    b.say("/clear")
    out, req = b.say("count", [call("function manual"), reply("It is loaded"), call(load(BAD)), reply("I corrected it"), call(load(COUNTER) + "\nrule create count every 10ms do call count"), reply("It is finished")], ["y"])
    assert "loaded no function" in out and "did not try again" in out and "count is active" in outputs(req[5])[0], out
    b.say("! rule rm count")
    b.say("! function rm count")
    out, req = b.say("count", [call(load(BAD)), reply("I will correct the function"), call(load(COUNTER) + "\nrule create count every 10ms do call count"), reply("It is finished")], ["y"])
    assert "last command failed" in req[2]["messages"][-1]["content"] and "count is active" in outputs(req[3])[0], req
    b.say("! rule rm count")
    b.say("! function rm count")
    out, req = b.say("count", [call(load(BAD)), reply("I will correct the function"), reply("It is not finished")])
    assert out.count("did not try again") == 1 and "It is not finished" in out and "did not change the board" in out, out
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

    # Functions that are kept. Restarting is tested on the board, as QEMU has no flash. Rules: see rules.py
    b.say("/clear")
    long = ".func long\nli t0, 1\n" + "sltiu t0, t0, -2048\n" * 120 + "ret"
    out, req = b.say("load", [call("function manual"), call(load(COUNTER) + "\nfunction save cout\nstatus"), call("function save count"), call(load(long)),
                              reply("fine"), reply("fine")], ["y"] * 2)
    assert "error: there is no function 'cout', only count" in outputs(req[2])[0], req[2]
    assert outputs(req[3]) == ["ok: function count is saved, it is still there after a restart"], req[3]
    assert "longer than 2048 bytes" in outputs(req[4])[0], req[4]
    out = b.say("/status")[0]
    assert "function count: saved" in out and "no rules are active" in out, out
    b.say("/clear")
    b.say("again", [call("function manual"), call(load(COUNTER)), call(load(COUNTER.replace("1", "2"))), reply("fine")], ["y"] * 2)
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
                    "rule test soon after 3 do call give_number; notify soon"), reply("fine")], ["y"])
    time.sleep(1.5)
    assert "Now give_number is 5" in b.say("! rule list")[0]
    begin = time.time()
    _, req = b.say("fix it", [call(give(9)), reply("fine")], ["y"])
    assert outputs(req[1]) == ["ok: the new version of give_number is loaded, and these rules use it from now on: big soon. "
                               "To run it once: function call give_number"], req[1]
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "Now give_number is 9" in out and "pin led (GPIO8): on" in out and "function give_number: saved" in out, out
    b.wait(r"\[notify\] soon: soon\n> ")
    assert time.time() - begin < 2.5, "the delay began again"
    # Not with other numbers, and pins with confirm need a yes
    _, req = b.say("numbers", [call(load(".func give_number\naddi a0, a0, 1\nret")), reply("fine"), reply("fine")])
    assert "error: rule big uses give_number with 0 numbers, but this version needs 1" in outputs(req[1])[0], req[1]
    pump = load(".func give_number\nli a0, water_pump\nli a1, 1\ncall set_pin\nli a0, 3\nret")
    b.say("pump", [call(pump)], ["y", "n"])
    assert "Now give_number is 9" in b.say("! rule list")[0]
    b.say("pump", [call(pump), reply("fine")], ["y", "y"])
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "Now give_number is 3" in out and "pin led (GPIO8): off" in out and "water_pump (GPIO5): on" in out, out
    # The pins of the old version do not stay on
    b.say("fail", [call(load(".func give_number\nfail 3")), reply("fine")], ["y"])
    assert "water_pump (GPIO5): off" in b.say("/status")[0]
    # A rule that was stopped goes on
    b.say("! rule create often every 10ms do call give_number")
    b.wait(r"often kept failing and was stopped \(error code 3\)\n> ")
    assert "It was stopped after failures" in b.say("! rule list")[0]
    b.say("fixed", [call(give(1)), reply("fine")], ["y"])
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
    assert out[0] == "nothing is remembered" and out[1].startswith("error: there is no nope"), out
    assert "0 bytes" in out[2], out
    assert "not a name" in out[3] and "201 bytes" in out[4] and "not a name" in out[5], out
    assert out[6] == "ok: remembered sht31: at 0x44, it's 2400 then \"direct_read\" 6", out
    assert out[7] == "ok: remembered EE: at 50" and out[8].endswith("6\nEE: at 50"), out
    assert "wanted you to remember" not in req[0]["messages"][0]["content"]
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
