#!/usr/bin/env python3
"""Chats with the firmware in QEMU while playing the LLM with scripted answers."""

import json
import re
import sys
import time
import traceback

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


def load(program):
    return f"load <<EOF\n{program}\nEOF"


COUNTER = ".func count\nlw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret"
BAD = ".func count\nlw t0, ctx.nope\nret"
# Uses the functions i2c_read and i2c_write
EEPROM = """.func eeprom
# write 3 bytes from register 4 on
li a0, 0x50
li a1, 4
li a2, 0x923456
li a3, 3
call i2c_write
sw a0, ctx.s0
# read them again
li a0, 0x50
li a2, 3
call i2c_read
sw a0, ctx.s1
# only the last two
li a0, 0x50
li a1, 5
li a2, 2
call i2c_read
sw a0, ctx.s2
# nobody has this address
li a0, 0x51
call i2c_read
sw a0, ctx.s3
li a0, 0x51
call i2c_write
sw a0, ctx.s4
# too many bytes
li a0, 0x50
li a2, 4
call i2c_read
sw a0, ctx.s5
ret"""


def test(b):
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
    assert body["messages"][1]["content"].startswith("[temp: 25 C\n")
    assert body["messages"][1]["content"].endswith("off\nnothing is running]\n\nhello")
    assert "Never ask for permission to run a command" in body["messages"][0]["content"]
    # Pins from the devicetree
    for line in ("- led: On-board LED. GPIO8\n",
                 '- water_pump: Pump for the "tank". GPIO5. '
                 "The firmware asks the user before switching it on\n"):
        assert line in body["messages"][0]["content"], line
    # The manual is only sent on request
    system = body["messages"][0]["content"]
    assert "Inputs that are always there: temp (chip temperature, degrees Celsius), time_ms (uptime)." in system, system
    tool = body["tools"][0]["function"]
    assert tool["name"] == "shell" and tool["parameters"]["required"] == ["command"], tool
    assert "\nload <<EOF - " in tool["description"] and "\nman asm  - " in tool["description"], tool
    assert "t0-t6" not in json.dumps(body), body
    yield "request format, model selection"

    # One-time action, with and without a text
    out, req = b.say("turn on the LED", [call("pin led on", text="fine"), reply("It shines now")])
    assert outputs(req[1]) == ["ok: led is on"] and "fine\n  $ pin led on\n  ok: led is on\n" in out, out
    assert "It shines now" in out and "did not change" not in out
    assert [m["role"] for m in req[1]["messages"]][-3:] == ["user", "assistant", "tool"]
    assert req[1]["messages"][-2]["content"] == "fine", req[1]
    assert "pin led (GPIO8): on" in b.say("/status")[0]
    # Text is never executed
    out, _ = b.say("how do I turn it off", [reply("Use:\n$ pin led off")])
    assert "did not change the board" in out and "pin led (GPIO8): on" in b.say("/status")[0], out
    out, req = b.say("turn off the LED", [reply("$ pin led off"), call("pin led off"), reply("fine")])
    assert "Call the tool" in req[1]["messages"][-1]["content"] and "only wrote the command" in out, out
    b.say("turn on the LED", [call("pin led on"), reply("fine")])
    b.say("turn off the LED", [call("pin GPIO8 off"), reply("fine")])
    assert "pin led (GPIO8): off" in b.say("/status")[0]
    yield "pin"

    # A pin with "confirm": the user is asked to switch it on, by any command, but not off
    out, _ = b.say("pump water", [call("pin water_pump on")], ["n"])
    assert "About to use water_pump (GPIO5)" in out and "water_pump (GPIO5): off" in b.say("/status")[0], out
    out, req = b.say("pump water", [call("pin water_pump on"), reply("fine")], ["y"])
    assert outputs(req[1]) == ["ok: water_pump is on"]
    out = b.say("/status")[0]
    assert "water_pump (GPIO5): on" in out and "led (GPIO8): off" in out, out
    b.say("stop", [call("pin water_pump off"), reply("fine")])
    assert "water_pump (GPIO5): off" in b.say("/status")[0]
    out, _ = b.say("blink", [call("pin water_pump blink")], ["n"])
    assert "Cancelled" in out and "nothing is running" in b.say("/status")[0], out
    yield "pin that needs confirmation"

    over, bad = "error: the ranges for on and off overlap", "error: rule needs one limit"
    hot = "ok: led_rule is running every 100 ms: led on when temp > 45, off when temp < 42"
    cases = [
        ("ls -la", "error: ls: command not found. This is not Linux"), ("", "error: "),
        ("devmem 0", "error: "), ("man", "error: man: command"), ("help pin", "status  - inputs"), ("helpx", "error: "),
        ("status", "temp: 25 C"), ("status  # look", "temp: 25 C"), ("help", "status  - inputs"),
        ("pin led", "error: pin: wrong parameter count\nusage: pin PIN on|off"), ("pin nope on", "error: there is no pin 'nope', only led water_pump button\nusage: pin PIN on|off"),
        ("pin led maybe", "error: 'maybe' must be on, off or blink MS\nusage: pin PIN on|off\nusage: pin PIN blink MS"), ('pin "led" off', "ok: led is off"),
        ("rule led on temp -gt 45 off temp -lt 42", hot), ("rule led on temp>45 off temp<42", bad), ("rule led on temp -gt 45 off time_ms -lt 42", bad),
        ("rule led on temp -ge 46 off temp -le 41", hot), ("pin led on", "error: the pin is used by led_rule. If the user wants that, stop it first: stop led_rule"),
        ("rule led on temp -ge 45 off temp -lt 45", "ok: led_rule is running every 100 ms: led on when temp > 44, off when temp < 45"),
        ("rule led on temp -lt 10 off temp -gt 20", "ok: led_rule is running every 100 ms: led on when temp < 10, off when temp > 20"),
        ("rule led on temp -gt 20 off temp -lt 30", over), ("rule led on temp -gt 20 off temp -gt 30", bad),
        ("rule led above 45 off 42", bad), ("rule led on temp -gt 45", bad), ("rule led on temp -gt 4x off temp -lt 2", bad),
        ("rule led on hum -gt 45 off hum -lt 42", "error: there is no input 'hum', only time_ms temp"),
        ("pin led blink", "ok: led_rule is running every 500 ms: led toggles"),
        ("pin led blink 200", "ok: led_rule is running every 200 ms: led toggles"),
        ("pin led blink fast", "error: 'fast' must be a number"), ("pin led blink 15", "error: the time must be a multiple of 10 ms"),
        ("rule temp_led on temp -gt 45 off temp -lt 42", "error: there is no pin 'temp_led', only led water_pump button\nusage: rule PIN on"), ("stop led_rule", "ok: led_rule is stopped, its pins are off"), ("stop led_rule", "error: 'led_rule' is not running"),
    ]
    for i in range(0, len(cases), 5):
        part = cases[i:i + 5]
        failed = part[-1][1].startswith("error")  # then the LLM is reminded once
        out, req = b.say("try this", [call(*(c for c, _ in part))] + [reply("fine")] * (1 + failed))
        for (c, e), x in zip(part, outputs(req[1]), strict=True):
            assert x.startswith(e) or re.match(e, x), (c, e, x)
    assert "temp: 25 C" in b.say("! status")[0] and "command not found" in b.say("! ls")[0]
    # Several lines in one call, up to the first error
    out, req = b.say("try this", [call("# off\n$ pin led on\npin led off\n", "pin led on\nls\nstatus", "help"), reply("fine")])
    r = outputs(req[1])
    assert r[0] == "ok: led is on\nok: led is off" and r[2].startswith("status  -"), r
    assert r[1].startswith("ok: led is on\nerror: ls:") and r[1].endswith("(The lines after it were not run.)"), r
    b.say("! pin led off")
    # Arguments that are not usable
    odd = json.loads(call("a", "b", "c"))
    for c, arguments in zip(odd["choices"][0]["message"]["tool_calls"], ["{", '{"cmd":"status"}', {"command": "status"}]):
        c["function"]["arguments"] = arguments
    out, req = b.say("try this", [json.dumps(odd), reply("fine")])
    r = outputs(req[1])
    assert "command is missing" in r[0] and "command is missing" in r[1] and "temp: 25" in r[2], r
    yield "all commands"

    # Commands of the user: without the LLM, which sees them in the next message
    b.say("/clear")
    assert "ok: led is on" in b.say("!pin led on")[0] and "ok: led is off" in b.say("\uff01 pin led off")[0]
    assert "command not found" in b.say("!")[0]
    messages = b.say("what did I do", [reply("fine")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system"] + ["user"] * 4, messages
    assert messages[1]["content"] == "(I ran this command myself)\n$ pin led on\nok: led is on", messages[1]
    yield "commands of the user"

    # Rules really run: QEMU always reports 25 degrees
    b.say("! rule led on temp -gt 20 off temp -lt 15")
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "running led_rule: every 100 ms" in out, out
    b.say("! rule led on temp -lt 20 off temp -gt 22")
    time.sleep(0.3)
    assert "led (GPIO8): off" in b.say("/status")[0]
    b.say("! pin led blink 50")
    time.sleep(0.5)
    runs = int(re.search(r"running led_rule: every 50 ms, (\d+) runs", b.say("/status")[0])[1])
    assert runs >= 8, runs
    b.say("! stop led_rule")
    yield "rules"

    # Input pins: read by rules, notifications and programs, but never switched
    assert "pin button (GPIO9): off" in b.say("/status")[0]
    assert "error: button is an input and cannot be switched. It is off now" in b.say("! pin button on")[0]
    assert "error: button is an input" in b.say("! rule button on temp -gt 20 off temp -lt 10")[0]
    assert "ok: led_rule is running every 20 ms: led on when button > 0, off when button < 1" in b.say("! rule led on button -eq 1 off button -eq 0")[0]
    b.say("! notify button -eq 1")
    for state in ("on", "off", "on"):
        b.say(f"/sim button {state}")
        if state == "on" and "[notify]" not in b.log:
            b.wait(r"\[notify\] button_gt_0: 1\n> ")
        b.say("! sleep 0.2")
        out = b.say("/status")[0]
        assert f"led (GPIO8): {state}" in out and f"button (GPIO9): {state}" in out, out
    b.say("/sim button off")
    assert re.search(r"button_gt_0 notified the user: 1, [12] times", b.say("howdy", [reply("howdy")])[1][0]["messages"][-1]["content"])
    assert "ok: pin_get returned 0" in b.say("! call pin_get button")[0]
    assert "error: pulse_us returned -1" in b.say("! call pulse_us button 1 20000")[0]
    b.say("! stop led_rule")
    b.say("! pin led blink 20")
    for level in (1, 0):
        us = int(re.search(r"returned (\d+)", b.say(f"! call pulse_us led {level} 90000")[0])[1])
        assert 15000 < us < 25000, us
    for bad in ("temp -eq 1", "button -eq 2", "button -eq"):
        assert "error: " in b.say(f"! notify {bad}")[0], bad
    b.say("! stop led_rule")
    b.say("! stop button_gt_0")
    yield "input pins"

    # Notifications: shown at once, above the line that is being typed, and told to the LLM once
    out, req = b.say("tell me above 20 degrees", [call("notify temp -gt 20"), reply("fine")])
    assert outputs(req[1]) == ["ok: temp_gt_20 is running every 1000 ms: it tells the user when temp > 20\nIt ends when the board "
                               "restarts. Only if the user asked for more, now call: boot add temp_gt_20"], req[1]
    b.send("turn on")
    b.wait(r"\[notify\] temp_gt_20: 25\n> turn on")
    messages = b.say(" the LED", [reply("fine")])[1][0]["messages"]
    assert re.search(r"\nnew: temp_gt_20 notified the user: 25, 1 times, the last \d+ s ago\]\n\nturn on the LED$", messages[-1]["content"]), messages[-1]
    time.sleep(2.5)  # still above the limit: not again
    assert b.say("howdy", [reply("howdy")])[1][0]["messages"][-1]["content"].count("new:") == 0 and b.log.count("[notify] temp") == 1
    b.say("! stop temp_gt_20")
    for c, name in (("temp -lt 30", "temp_lt_30"), ("temp -ge -5", "temp_gt_minus_6")):
        assert f"{name} is running" in b.say(f"! notify {c}")[0], c
        b.wait(rf"\[notify\] {name}: 25\n> ")
        b.say(f"! stop {name}")
    for c, e in (("temp -gt 99", "temp_gt_99 is running"), ("temp", "error: "), ("temp > 5", "error: notify needs one limit"),
                 ("hum -gt 5", "error: there is no input 'hum'")):
        assert e in b.say(f"! notify {c}")[0], c
    b.say("! stop temp_gt_99")
    # A program that reports all the time does not flood the screen
    b.say("/clear")
    b.say("! man asm")
    before = b.log.count("[notify]")
    b.say("keep talking", [call(load(".func noisy\nlw a0, ctx.s0\naddi a0, a0, 1\nsw a0, ctx.s0\ncall notify\nret") + "\nstart noisy 10"),
                    call(load(".func broken\nfail 7") + "\nstart broken 100"), reply("fine")], ["y", "y"])
    b.wait(r"\[notify\] broken kept failing and was stopped \(error code 7\)\n> ")
    time.sleep(1)
    content = b.say("what happened", [reply("fine")])[1][0]["messages"][-1]["content"]
    assert "\nnew: broken was stopped after failures, last code 7, 1 times" in content and "stopped after failures: broken: every 100 ms" in content, content
    assert int(re.search(r"new: noisy notified the user: \d+, (\d+) times", content)[1]) > 50, content
    assert b.log.count("[notify] noisy") == 1 and b.log.count("[notify]") == before + 2, b.log[-800:]
    b.say("! stop noisy")
    b.say("! stop broken")
    b.say("! rm noisy")
    b.say("! rm broken")
    # Shown at once for a new program with the same name, but nothing old after its end
    b.say("! notify temp -lt 30")
    b.wait(r"\[notify\] temp_lt_30: 25\n> ")
    b.say("! stop temp_lt_30")
    time.sleep(8)
    assert b.log.count("[notify] noisy") == 1 and "[notify]" not in b.say("/status")[0], b.log[-800:]
    yield "notifications"

    # Without the manual, nothing is loaded and nobody is asked. The rest of the answer was
    # written without it as well.
    b.say("/clear")
    out, req = b.say("count", [call(load(COUNTER), load("mov r1")), reply("fine"), reply("fine")])
    assert "Not loaded yet" in outputs(req[1])[0] and outputs(req[1])[1].startswith("Not run"), req[1]
    assert "hot5" not in out and "did not change the board" in out, out
    b.say("/clear")
    out, req = b.say("explain", [call("man asm"), reply("It is loaded"), reply("fine")])
    assert "No program was loaded" in req[2]["messages"][-1]["content"] and "loaded no program" in out, out
    manual = outputs(req[1])[0]
    assert "\ncall pin_set - a0 = pin" in manual and "\ncall i2c_read - a0 = device address" in manual, manual
    assert "ASSEMBLY MANUAL" in manual and "did not change the board" in out, req[1]
    yield "assembly manual"

    # The error goes back to the LLM without asking the user. Loading alone runs nothing.
    out, req = b.say("count", [call(load(BAD)), call(load(COUNTER)), call("start count 10"), reply("It is finished")], ["y"])
    assert 'line 2 "lw t0, ctx.nope": NAME: unknown name \'ctx.nope\'' in outputs(req[1])[0], req[1]
    assert outputs(req[2]) == ["ok: program count is loaded, but not running. Run it once with call count, or again and again "
                               "with start count MS"] and "nothing is running" not in outputs(req[3])[0], req[2]
    assert outputs(req[3])[0].startswith("ok: count is running every 10 ms\n"), req[3]
    assert "--- program count ---\nControls: no pins\n" + COUNTER in out, out
    out = b.say("/status")[0]
    assert "running count: every 10 ms" in out and "program count: not saved" in out, out
    # It is still there after stop. A new version only replaces it with the next start
    assert "ok: count is stopped" in b.say("! stop count")[0] and "program count" in b.say("/status")[0]
    assert "count is running every 50 ms" in b.say("! start count 50ms")[0]
    new = COUNTER.replace("t0, 1", "t0, -1")
    out, req = b.say("other", [call(load(new)), call("start count 50"), reply("fine")], ["y"])
    assert "The old version goes on until you use start again: start count 50" in outputs(req[1])[0], req[1]
    assert "It is still running, stop it" in b.say("! rm count")[0] and "running count" in b.say("/status")[0]
    b.say("! stop count")
    assert "there is no program 'count'. Load it first" in b.say("! start count 10")[0]
    # Nothing after a refusal, not even another request
    out, _ = b.say("count", [call(load(COUNTER), "pin led on")], ["n"])
    assert "Cancelled. What should be different?" in out and "led is on" not in out and "did not change" not in out, out
    req = b.say("never mind", [reply("fine")])[1]
    assert [m["content"] for m in req[0]["messages"]][-4:-1] == [
        "The user refused.", "Not run, because of the result before.", "Cancelled. What should be different?"], req
    out = b.say("/status")[0]
    assert "nothing is running" in out and "led (GPIO8): off" in out and "program" not in out, out
    yield "load, start, stop, rm: correction, permission, refusal"

    # The example of the manual must be valid. Unusual forms of the command
    example = manual.split("otherwise off:\n")[1].split("\n\n")[0].strip()
    assert "nothing is loaded yet" in manual.split(example)[1], manual
    assert example.startswith(".func hot5") and example.endswith("ret"), example
    ok = "ok: program hot5 is loaded"
    for text in (load(example), f"load <<'END'\n{example}\n  END\n", f"load <<EOF\n{example}",
                 f"load <<EOF\n\n# hot\n{example}\nEOF\nstatus"):
        out, req = b.say("in a row", [call(text), reply("fine")], ["y"])
        assert ok in outputs(req[1])[0] and "Controls: led (GPIO8)" in out, (text, req[1])
    out, req = b.say("replace", [call(f"rm hot5\n{load(COUNTER)}\nstart count 10\nstop count\nrm count"), reply("fine")], ["y"])
    assert [o.split()[1] + o.split()[-1] for o in outputs(req[1])[0].split("\n")] == [
        "programdeleted", "programMS", "countms", "endscount", "countoff", "programdeleted"], req[1]
    out, req = b.say("empty", [call("load <<EOF\nEOF"), call("load"), reply("fine"), reply("fine")])
    assert all("error: no program" in outputs(r)[0] for r in req[1:3]), req
    yield "unusual forms of load"

    # call: runs once and returns a result
    b.say("/clear")
    once = "load <<EOF\n.func read\nlw t1, ctx.s0\nlw t0, ctx.temp\nadd t0, t0, t1\nsw t0, ctx.s1\nli a0, led\nli a1, 1\ncall pin_set\nret\nEOF"
    out, req = b.say("read", [call("man asm"), call(once + "\ncall read"), reply("25")], ["y"])
    assert outputs(req[2])[0].endswith("\nok: read returned s0=0 s1=25"), req[2]
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "nothing is running" in out and "program read: not saved" in out, out
    assert "ok: read returned s0=5 s1=30" in b.say("! call read 5")[0]
    assert "ok: read returned s0=8 s1=33" in b.say("! call read led")[0] and "'x' is not a number" in b.say("! call read x")[0]
    out, req = b.say("broken", [call("load <<EOF\n.func x\nfail 7\nEOF\ncall x"), reply("fine"), reply("fine")], ["y"])
    assert outputs(req[1])[0].endswith("\nerror: x stopped with fail 7"), req[1]
    out, req = b.say("name", [call("load <<EOF\n.func i2c_read\nret\nEOF"), call("load <<EOF\n.func y\n.period 100\nret\nEOF"),
                              reply("fine"), reply("fine")])
    assert "i2c_read is a function of the firmware" in outputs(req[1])[0], req[1]
    assert "a program has no period, that is given when it is started: start y MS" in outputs(req[2])[0], req[2]
    # Loops, and one without an end
    pulses = manual.split("20 short pulses on this pin:\n")[1].split("\n\n")[0].strip()
    b.say("/clear")
    out, req = b.say("pulses", [call("man asm"), call(load(pulses) + "\ncall pulses\nrm pulses"),
                                call(load(".func forever\na: j a") + "\ncall forever"), call("start forever 10"), reply("fine")], ["y", "y"])
    assert "\nok: pulses returned s0=0\n" in outputs(req[2])[0], req[2]
    assert "forever was stopped because it ran longer than about 100 ms. Is there an endless loop?" in outputs(req[3])[0], req[3]
    b.wait(r"\[notify\] forever kept failing and was stopped \(it ran too long\)\n> ")
    assert "forever was stopped because it ran too long" in b.say("howdy", [reply("howdy")])[1][0]["messages"][-1]["content"]
    b.say("! stop forever")
    b.say("! rm forever")
    # It may not touch the pins of what is running
    b.say("! pin led blink")
    assert "GPIO_BUSY" in b.say("! call read")[0] and "running led_rule: " in b.say("/status")[0]
    b.say("! stop led_rule")
    b.say("! pin led off")
    # A pin with confirm: every time
    out, req = b.say("pump", [call("load <<EOF\n.func pump\nli a0, water_pump\nli a1, 1\ncall pin_set\nret\nEOF\ncall pump"), reply("fine")], ["y", "y"])
    assert "About to use water_pump" in out and "water_pump (GPIO5): on" in b.say("/status")[0], out
    b.say("! call pump", user=["n"])
    b.say("! start pump 100", user=["n"])
    b.say("! pin water_pump off")
    for name in ("read", "x", "pump"):
        b.say(f"! rm {name}")
    yield "call"

    # The simulated EEPROM, first with commands and then with a program
    out, req = b.say("search", [call("i2c scan"), call(
        "i2c write 50 4 92 34 56\nsleep 0.1\ni2c read 50 4 3", "i2c write 0x50 0x05\ni2c direct_read 50 2\ni2c read 50 6"),
        reply("fine")])
    assert outputs(req[1]) == ["1 device found: 0x50"], req[1]
    assert outputs(req[2]) == [
        "ok: device 0x50, register 0x04: wrote 3 bytes: 92 34 56\nok: waited 100 ms\n92 34 56\ndecimal: 146 52 86",
        "ok: device 0x50, register 0x05: sent without data\n34 56\ndecimal: 13398 if the high byte is first, "
        "22068 if the low byte is first\n56\ndecimal: 86"], req[2]
    # It may not be ready yet, so the same command may be tried again
    absent = call("i2c read 51 0 1")
    out, req = b.say("read", [absent, absent, absent, reply("fine"), reply("fine")])
    assert all(outputs(x)[0] == "error: device 0x51 does not answer" for x in req[1:4]), req[-1]
    cases = {"i2c read": "error: ", "i2c read a0 0": "error: 'a0' is not a 7-bit device address: a hexadecimal number from 0 to 7f",
             "i2c read 50 0 -1": "error: '-1' is not a number of bytes", "i2c read 50 0 0": "error: '0' is",
             "i2c read 50 0 21": "error: '21' is", "i2c direct_read 50 ffffffff": "error: 'ffffffff' is",
             "i2c write 50 4 100": "error: '100' is not one byte", "i2c write 50 4 0x": "error: '0x' is", "i2c write 50 12345": "error: '12345' is"}
    for c, e in cases.items():
        out = b.say(f"! {c}")[0]
        assert e in out and "\nusage: i2c " in out, (c, out)
    assert "command not found" in b.say("! i2c speed 1")[0]
    many = " ".join(f"{i:02x}" for i in range(0x40, 0x48))
    assert f"\n{many}" in b.say(f"! i2c write 50 40 {many}")[0] + b.say("! i2c read 50 40 8")[0]
    b.say("! i2c write 50 4 " + "0 " * 32)  # the longest one
    out, req = b.say("write", [call("man asm"), call(load(EEPROM) + "\ncall eeprom\nrm eeprom"), reply("fine")], ["y"])
    assert f"\nok: eeprom returned s0=0 s1={0x923456} s2={0x3456} s3=-1 s4=-1 s5=-1\n" in outputs(req[2])[0], req[2]
    b.say("! i2c write 50 40 01 2c ff fe 85")
    for args, expected in {
            "40 2": "01 2c\ndecimal: 300 if the high byte is first, 11265 if the low byte is first",
            "42 2": "ff fe\ndecimal: 65534 (signed -2) if the high byte is first, 65279 (signed -257) if the low byte is first",
            "44": "85\ndecimal: 133 (signed -123)", "41": "2c\ndecimal: 44",
            "40 3": "01 2c ff\ndecimal: 1 44 255"}.items():
        assert b.say(f"! i2c read 50 {args}")[0].endswith("\n" + expected), (args, expected)
    assert "decimal" not in b.say("! i2c read 50 40 9")[0]
    assert "ok: device 0x50, register 0x0040: wrote 1 byte: 07" in b.say("! i2c write 50 0040 7")[0]
    yield "I2C"

    # The same functions as in programs
    b.say("/clear")
    b.say("! i2c write 50 40 01 2c")
    for c, e in {"i2c_read 0x50 0x40 2": "ok: i2c_read returned 300 (0x12c)", "i2c_read 80 64 1": "ok: i2c_read returned 1 (0x1)",
                 "i2c_write 0x50 0x40 -2 2": "ok: i2c_write returned 0 (0x0)", "pin_get led": "ok: pin_get returned 0 (0x0)",
                 "i2c_read 0x51 0 1": "error: i2c_read returned -1. a0 = device address",
                 "i2c_read 0x50 0x40": "error: i2c_read needs 3 numbers", "i2c_read 0x50 40h 1": "error: '40h' is not a number",
                 "pin_set led 1": "error: there is no 'pin_set' to call, only and:\npin_get - ", "notify 1": "error: there is no",
                 }.items():
        assert e in b.say(f"! call {c}")[0], (c, e)
    assert "ff fe" in b.say("! i2c read 50 40 2")[0]
    assert "led (GPIO8): off" in b.say("/status")[0]
    yield "call: functions"

    # A shared value: a program reads the "sensor", a rule and a notification use it
    sensor = (".func sensor\n.out humidity\nli a0, 0x50\nli a1, 0x20\nli a2, 1\ncall i2c_read\nbltz a0, bad\n"
              "sw a0, ctx.humidity\nret\nbad:\nfail 1")
    b.say("! i2c write 50 20 41")
    out, req = b.say("fan", [call("man asm"), call("rule led on humidity -gt 70 off humidity -lt 60"),
                             call(load(sensor) + "\ncall sensor\nstart sensor 100\nrule led on humidity -gt 70 off humidity -lt 60\nsleep 0.5\nstatus"),
                             reply("fine")], ["y"])
    assert "no input 'humidity', only time_ms temp led water_pump button. Others, for example" in outputs(req[2])[0], req[2]
    out = outputs(req[3])[0]
    assert "ok: sensor returned s0=0 humidity=65\n" in out and "led on when humidity > 70" in out and "\nhumidity: 65 (from sensor)\n" in out and "led (GPIO8): off" in out, out
    b.say("! i2c write 50 20 50")
    b.say("! sleep 0.5")
    out = b.say("/status")[0]
    assert "humidity: 80 (from sensor)" in out and "led (GPIO8): on" in out, out
    # Without the sensor, the LED must not stay on
    b.say("! stop sensor")
    b.say("! sleep 0.3")
    out = b.say("/status")[0]
    assert "led (GPIO8): off" in out and "humidity: no value, nothing provides it" in out, out
    assert "waiting for a shared value, pins off: led_rule: every" in out, out
    assert "has no value yet" in b.say("once", [call("man asm"), call("load <<EOF\n.func x\nlw t0, ctx.humidity\nsw t0, ctx.s0\nret\nEOF\ncall x"),
                                                reply("no"), reply("no")], ["y"])[0]
    b.say("! stop led_rule")
    b.say("! rm x")
    b.say("! rm sensor")
    assert "humidity" not in b.say("/status")[0]
    # The same without writing a program
    b.say("! i2c write 50 20 41")
    assert "ok: read_humidity is running every 1000 ms: input humidity, now 65" in b.say("! input humidity i2c_read 0x50 0x20 1")[0]
    b.say("! rule led on humidity -gt 70 off humidity -lt 60")
    b.say("! i2c write 50 20 50")
    b.say("! sleep 1.3")
    out = b.say("/status")[0]
    assert "humidity: 80 (from read_humidity)" in out and "led (GPIO8): on" in out, out
    for c, e in {"input x i2c_read 0x51 0x20 1": "error: i2c_read returned -1", "input x nope 1": "error: there is no 'nope' to call",
                 "input temp i2c_read 0x50 0x20 1": "DIRECTIVE: temp has a fixed meaning", "input a-b i2c_read 0x50 0 1": "error: line 1",
                 "input " + "x" * 16 + " i2c_read 0x50 0 1": "is longer than 15", "input x pin_set led 1": "there is no 'pin_set' to call"}.items():
        assert e in b.say("! " + c)[0], (c, b.log[-400:])
    b.say("! stop read_humidity")
    b.say("! stop led_rule")
    yield "shared values, input"

    start = time.time()
    assert "ok: waited 1500 ms" in b.say("! sleep 1.5")[0] and 1.4 < time.time() - start < 3
    for bad in ("x", "-1", "61", "1.5m", "99999999999"):
        assert "must be a number of seconds up to 60\nusage: sleep SECONDS" in b.say(f"! sleep {bad}")[0], bad
    b.send("! sleep 30\r")
    time.sleep(0.5)
    b.send(b"\x03")
    assert "The user stopped it" in b.wait(r"> $")[2]
    yield "sleep"

    # The same mistake again: not tried, then stopped, but remembered for a hint of the user
    b.say("/clear")
    b.say("! man asm")
    out, req = b.say("count", [call(load(BAD)), call(load(BAD)), call(load(BAD), "pin led on")])
    assert "exactly the same" in outputs(req[2])[0] and "keeps coming back" in out, out
    assert "led is on" not in out and "did not change the board" in out, out
    messages = b.say("use ctx.s0", [reply("fine")])[1][0]["messages"]
    assert "keeps coming back" in messages[-2]["content"] and "ctx.nope" in json.dumps(messages), messages
    # Not a mistake if something changed in between
    b.say("! pin led blink")
    out, req = b.say("turn off the LED", [call("pin led off"), call("stop led_rule", "pin led off"), reply("fine")])
    assert outputs(req[2]) == ["ok: led_rule is stopped, its pins are off",
                               "ok: led is off"], req[2]
    # Announced, but not done: reminded, and again after the next command, but not twice in a row
    b.say("/clear")
    out, req = b.say("count", [call("man asm"), reply("It is loaded"), call(load(BAD)), reply("I corrected it"), call(load(COUNTER) + "\nstart count 10"), reply("It is finished")], ["y"])
    assert "loaded no program" in out and "did not try again" in out and "count is running" in outputs(req[5])[0], out
    b.say("! stop count")
    out, req = b.say("count", [call(load(BAD)), reply("I will correct the program"), call(load(COUNTER) + "\nstart count 10"), reply("It is finished")], ["y"])
    assert "last command failed" in req[2]["messages"][-1]["content"] and "count is running" in outputs(req[3])[0], req
    b.say("! stop count")
    out, req = b.say("count", [call(load(BAD)), reply("I will correct the program"), reply("It is not finished")])
    assert out.count("did not try again") == 1 and "It is not finished" in out and "did not change the board" in out, out
    yield "repeated mistakes"

    # /debug shows only new messages, the reasoning and the untouched answer
    assert "Usage" in b.say("/debug")[0]
    b.say("/debug on")
    first = json.loads(call("pin led off", text="all right"))
    first["usage"] = {"prompt_tokens": 12, "completion_tokens": 34}
    first["choices"][0]["message"]["reasoning_content"] = "let me think"
    first = json.dumps(first)
    out, _ = b.say("turn off the LED", [first, reply("fine")])
    for part in ("--- sent ---\n[temp: 25 C\n", "]\n\nturn off the LED\n", "--- reasoning ---\nlet me think\n",
                 "--- answer ---\nall right\n--- commands ---\npin led off\n", "12 tokens in, 34 tokens out, finish reason tool_calls",
                 "--- sent ---\nok: led is off\n"):
        assert out.count(part) == 1, (part, out)
    b.say("/debug raw")
    out, _ = b.say("howdy", [reply("howdy")])
    sent = json.loads(re.search(r"--- sent ---\n(.*?)\n", out)[1])
    assert sent["messages"][0]["role"] == "system" and '--- received ---\n{"choices"' in out, out
    b.say("/debug off")
    assert "---" not in b.say("howdy", [reply("howdy")])[0]
    yield "/debug"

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
    cut_off = call("pin led on", "load <<EOF\n.fu", reason="length")
    out, req = b.say("this fails", [cut_off, cut_off])
    assert "cut off because" in out and "led is on" not in out and "cut off" in req[1]["messages"][-1]["content"], out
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
    out, _ = b.say("keep trying", [status] * 19 + [call("pin led on")])
    assert "not finished after 20 tries" in out and "led is on" not in out and "The board was not changed" in out, out
    # What was done is remembered, although the turn failed
    out, _ = b.say("turn on the LED", [call("pin led on"), CANCEL])
    assert "Cancelled. What was done before still applies" in out, out
    messages = b.say("what did you do", [reply("turn on the LED")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "tool", "assistant", "user"]
    assert messages[3]["content"] == "ok: led is on"
    assert messages[4]["content"].startswith("(Stopped here"), messages[4]
    b.say("turn off the LED", [call("pin led off"), reply("fine")])
    yield "failures, reasoning text, round limit"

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

    # Programs that are kept, and commands at boot. Restarting is tested on the board, as QEMU has no flash.
    b.say("/clear")
    long = ".func long\nli t0, 1\n" + "sltiu t0, t0, -2048\n" * 120 + "ret"
    out, req = b.say("load", [call("man asm"), call(load(COUNTER) + "\nsave cout\nstatus"), call("save count"), call(load(long)),
                              reply("fine"), reply("fine")], ["y"] * 2)
    assert "error: there is no program 'cout', only: count. Load it first" in outputs(req[2])[0], req[2]
    assert outputs(req[3]) == ["ok: program count is saved, you can still use it after a restart"], req[3]
    assert "longer than 2048 bytes" in outputs(req[4])[0], req[4]
    out = b.say("/status")[0]
    assert "program count: saved" in out and "nothing is running" in out and "boot" not in out, out
    b.say("/clear")
    b.say("again", [call("man asm"), call(load(COUNTER)), call(load(COUNTER.replace("1", "2"))), reply("fine")], ["y"] * 2)
    assert "program count: an older version is saved" in b.say("/status")[0]
    assert "nothing runs at boot" in b.say("! boot")[0]
    out, req = b.say("also after a restart", [call("rule led on temp -gt 65  off temp -lt 60\nboot add led_rule"),
                                              call("boot add rule led on temp -gt 6 off temp -lt 5", "boot add nope", "boot add", "boot add start count 100",
                                                   "boot add boot rm 1", "boot add no such", "boot"), reply("fine")])
    assert outputs(req[1])[0].endswith("\nok: this runs at every boot: rule led on temp -gt 65  off temp -lt 60"), req[1]
    r = outputs(req[2])
    assert all("start it first" in x and "usage: boot add NAME" in x for x in r[:4]) and all("cannot run at boot" in x for x in r[4:6]), r
    assert r[6] == "1: rule led on temp -gt 65  off temp -lt 60", r
    assert "at every boot:\n1: rule led on" in b.say("/status")[0]
    # What needs a yes to run also needs one here
    b.say("! start count 100")
    assert "At every boot, this will run without asking: start count 100" in b.say("! boot add count", user=["n"])[0]
    assert "The program count is not saved, so it would be missing then: also run save count" in b.say("! boot add count", user=["y"])[0]
    b.say("! save count")
    b.say("! stop count")
    assert "start it first" in b.say("! boot add count")[0]
    assert "not saved" not in b.say("! boot add pin water_pump on ", user=["y"])[0]
    assert "1: rule led" in b.say("! stop led_rule")[0]
    assert "there is no line 4. There are:\n1: rule" in b.say("! boot rm 4")[0]
    b.say("! boot rm 2")
    assert b.say("! boot")[0].endswith("\n1: rule led on temp -gt 65  off temp -lt 60\n2: pin water_pump on")
    b.say("! boot rm 1")
    b.say("! boot rm 1")
    assert "is deleted" in b.say("! rm count")[0]
    out = b.say("/status")[0]
    assert "nothing is running" in out and "program" not in out and "boot" not in out, out
    yield "save, boot"

    # What is remembered is part of every request, also after /clear
    b.say("/clear")
    _, req = b.say("remember this", [call("remember", "forget nope"),
                            call("remember x"), call('remember "two words"'), call("remember much " + "x" * 201),
                            call("remember " + "n" * 16 + " x"),
                            call("remember sht31 at 0x44, it's 2400 then \"direct_read\" 6",
                                 'remember EE: "at 50"', "remember"), reply("fine")])
    out = [o for r in req[1:] for o in outputs(r)]
    assert out[0] == "nothing is remembered" and out[1].startswith("error: there is no nope"), out
    assert "0 bytes" in out[2] and "usage: remember [NAME TEXT]" in out[2], out
    assert "not a name" in out[3] and "201 bytes" in out[4] and "not a name" in out[5], out
    assert out[6] == "ok: remembered sht31: at 0x44, it's 2400 then \"direct_read\" 6", out
    assert out[7] == "ok: remembered EE: at 50" and out[8].endswith("6\nEE: at 50"), out
    assert "wanted you to remember" not in req[0]["messages"][0]["content"]
    b.say("/clear")
    b.say("! remember ee \u4f4d\u5740 50")
    system = b.say("howdy", [reply("howdy")])[1][0]["messages"][0]["content"]
    assert "- ee: \u4f4d\u5740 50\n" in system and "EE" not in system and "- sht31: at 0x44" in system, system
    # The oldest is forgotten; remembering it again makes it new
    for i in range(6):
        assert "forgotten" not in b.say(f"! remember n{i} x{i}")[0]
    assert "forgotten" not in b.say("! remember SHT31 y")[0]
    assert "forgotten. Tell the user: ee: \u4f4d\u5740 50" in b.say("! remember n6 x")[0]
    assert "n0: x0" in b.say("! remember n7 x")[0]
    assert "ok: forgot n3" in b.say("! forget n3")[0]
    assert "forgotten" not in b.say("! remember n8 x")[0]
    out = b.say("! remember")[0]
    assert re.findall(r"^(\w+): ", out, re.M) == ["SHT31", "n6", "n7", "n1", "n2", "n8", "n4", "n5"], out
    for name in ["sht31", "n1", "n2", "n4", "n5", "n6", "n7", "n8"]:
        assert f"ok: forgot {name}" in b.say(f"! forget {name}")[0]
    assert "nothing is remembered" in b.say("! remember")[0]
    yield "remember, forget"

    # One turn that does not fit: no call may be left without a result
    b.say("/clear")
    out, _ = b.say("too much", [call("pin led on"), call("man asm"), call(*["man asm"] * 12)])
    assert "does not fit" in out and "What was done before still applies" in out, out
    messages = b.say("howdy", [reply("howdy")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "user"], messages
    yield "a turn that is too long"


def main():
    board = Board(sys.argv[1])
    try:
        for name in test(board):
            print(f"[PASS] {name}", flush=True)
    except AssertionError as e:
        line = traceback.extract_tb(e.__traceback__)[1].lineno
        print(f"[FAIL] line {line}: {e}\n--- last output ---\n{board.log[-1500:]}")
        return 1
    finally:
        board.proc.kill()
    print("CHAT TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
