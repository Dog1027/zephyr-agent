#!/usr/bin/env python3
"""Chats with the firmware in QEMU while playing the LLM with scripted answers."""

import json
import re
import sys
import time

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


COUNTER = ".func count\n.period 10\nlw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret"
BAD = ".func count\n.period 10\nlw t0, ctx.nope\nret"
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
    b.wait(r"輸入 /help 查看說明\n")
    b.wait(r"> ")

    # The list of FLM is long and includes models that are not downloaded
    models = json.dumps({"data": [{"id": f"m{i}", "installed": i % 50 == 0, "x": "y" * 250}
                                  for i in range(100)]})
    out, req = b.say("你好", [models])
    assert "  m0\n  m50\n" in out and "m1\n" not in out and "請用 /model" in out, out
    assert req == ["/models"]
    b.say("/model qwen3:4b")
    out, req = b.say("你好", [reply("你好！需要什麼？")])
    assert "你好！需要什麼？\n（這次沒有更改板子）" in out, out
    body = req[0]
    assert body["model"] == "qwen3:4b" and body["stream"] is False
    assert [m["role"] for m in body["messages"]] == ["system", "user"]
    assert body["messages"][1]["content"].startswith("[temp: 25 C\n")
    assert body["messages"][1]["content"].endswith("off\nno functions loaded]\n\n你好")
    assert "Never ask for permission to run a command" in body["messages"][0]["content"]
    # Pins from the devicetree
    for line in ("- led: On-board LED. GPIO8\n",
                 '- water_pump: Pump for the "tank". GPIO5. '
                 "The firmware asks the user before switching it on\n"):
        assert line in body["messages"][0]["content"], line
    # The manual is only sent on request
    system = body["messages"][0]["content"]
    assert "Inputs: temp (chip temperature, degrees Celsius), time_ms (uptime)." in system, system
    tool = body["tools"][0]["function"]
    assert tool["name"] == "shell" and tool["parameters"]["required"] == ["command"], tool
    assert "\nload <<EOF - " in tool["description"] and "\nman asm  - " in tool["description"], tool
    assert "t0-t6" not in json.dumps(body), body
    yield "request format, model selection"

    # One-time action, with and without a text
    out, req = b.say("開燈", [call("pin led on", text="好"), reply("已開燈")])
    assert outputs(req[1]) == ["ok: led is on"] and "好\n  $ pin led on\n  ok: led is on\n" in out, out
    assert "已開燈" in out and "沒有更改" not in out
    assert [m["role"] for m in req[1]["messages"]][-3:] == ["user", "assistant", "tool"]
    assert req[1]["messages"][-2]["content"] == "好", req[1]
    assert "pin led (GPIO8): on" in b.say("/status")[0]
    # Text is never executed
    out, _ = b.say("怎麼關燈", [reply("可以用：\n$ pin led off")])
    assert "沒有更改板子" in out and "pin led (GPIO8): on" in b.say("/status")[0], out
    out, req = b.say("關燈", [reply("$ pin led off"), call("pin led off"), reply("好")])
    assert "Call the tool" in req[1]["messages"][-1]["content"] and "只寫出指令" in out, out
    b.say("開燈", [call("pin led on"), reply("好")])
    b.say("關燈", [call("pin GPIO8 off"), reply("好")])
    assert "pin led (GPIO8): off" in b.say("/status")[0]
    yield "pin"

    # A pin with "confirm": the user is asked to switch it on, by any command, but not off
    out, _ = b.say("抽水", [call("pin water_pump on")], ["n"])
    assert "即將使用 water_pump（GPIO5）" in out and "water_pump (GPIO5): off" in b.say("/status")[0], out
    out, req = b.say("抽水", [call("pin water_pump on"), reply("好")], ["y"])
    assert outputs(req[1]) == ["ok: water_pump is on"]
    out = b.say("/status")[0]
    assert "water_pump (GPIO5): on" in out and "led (GPIO8): off" in out, out
    b.say("停", [call("pin water_pump off"), reply("好")])
    assert "water_pump (GPIO5): off" in b.say("/status")[0]
    out, _ = b.say("閃", [call("pin water_pump blink")], ["n"])
    assert "已取消" in out and "no functions" in b.say("/status")[0], out
    yield "pin that needs confirmation"

    over, bad = "error: the ranges for on and off overlap", "error: rule needs one limit"
    hot = "ok: function led_rule is running every 100 ms: led on when temp > 45, off when temp < 42"
    cases = [
        ("ls -la", "error: ls: command not found. This is not Linux"), ("", "error: "),
        ("devmem 0", "error: "), ("man", "error: man: command"), ("help pin", "status  - inputs"), ("helpx", "error: "),
        ("status", "temp: 25 C"), ("status  # look", "temp: 25 C"), ("help", "status  - inputs"),
        ("pin led", "error: pin: wrong parameter count\nusage: pin PIN on|off"), ("pin nope on", "error: there is no pin 'nope', only led water_pump\nusage: pin PIN on|off"),
        ("pin led maybe", "error: 'maybe' must be on, off or blink MS\nusage: pin PIN on|off\nusage: pin PIN blink MS"), ('pin "led" off', "ok: led is off"),
        ("rule led on temp -gt 45 off temp -lt 42", hot), ("rule led on temp>45 off temp<42", bad), ("rule led on temp -gt 45 off time_ms -lt 42", bad),
        ("rule led on temp -ge 46 off temp -le 41", hot), ("pin led on", "error: the pin is used by function led_rule"),
        ("rule led on temp -ge 45 off temp -lt 45", "ok: function led_rule is running every 100 ms: led on when temp > 44, off when temp < 45"),
        ("rule led on temp -lt 10 off temp -gt 20", "ok: function led_rule is running every 100 ms: led on when temp < 10, off when temp > 20"),
        ("rule led on temp -gt 20 off temp -lt 30", over), ("rule led on temp -gt 20 off temp -gt 30", bad),
        ("rule led above 45 off 42", bad), ("rule led on temp -gt 45", bad), ("rule led on temp -gt 4x off temp -lt 2", bad),
        ("rule led on hum -gt 45 off hum -lt 42", "error: there is no input 'hum', only time_ms temp"),
        ("pin led blink", "ok: function led_rule is running every 500 ms: led toggles"),
        ("pin led blink 200", "ok: function led_rule is running every 200 ms: led toggles"),
        ("pin led blink fast", "error: 'fast' must be a number"), ("pin led blink 15", 'error: line 2 ".period 15": RANGE'),
        ("rule temp_led on temp -gt 45 off temp -lt 42", "error: there is no pin 'temp_led', only led water_pump\nusage: rule PIN on"), ("kill led_rule", "ok: led_rule removed"), ("kill led_rule", "error: there is no function 'led_rule'"),
    ]
    for i in range(0, len(cases), 5):
        part = cases[i:i + 5]
        failed = part[-1][1].startswith("error")  # then the LLM is reminded once
        out, req = b.say("試試", [call(*(c for c, _ in part))] + [reply("好")] * (1 + failed))
        for (c, e), x in zip(part, outputs(req[1]), strict=True):
            assert x.startswith(e) or re.match(e, x), (c, e, x)
    assert "temp: 25 C" in b.say("! status")[0] and "command not found" in b.say("! ls")[0]
    # Several lines in one call, up to the first error
    out, req = b.say("試試", [call("# off\n$ pin led on\npin led off\n", "pin led on\nls\nstatus", "help"), reply("好")])
    r = outputs(req[1])
    assert r[0] == "ok: led is on\nok: led is off" and r[2].startswith("status  -"), r
    assert r[1].startswith("ok: led is on\nerror: ls:") and r[1].endswith("(The lines after it were not run.)"), r
    b.say("! pin led off")
    # Arguments that are not usable
    odd = json.loads(call("a", "b", "c"))
    for c, arguments in zip(odd["choices"][0]["message"]["tool_calls"], ["{", '{"cmd":"status"}', {"command": "status"}]):
        c["function"]["arguments"] = arguments
    out, req = b.say("試試", [json.dumps(odd), reply("好")])
    r = outputs(req[1])
    assert "command is missing" in r[0] and "command is missing" in r[1] and "temp: 25" in r[2], r
    yield "all commands"

    # Commands of the user: without the LLM, which sees them in the next message
    b.say("/clear")
    assert "ok: led is on" in b.say("!pin led on")[0] and "ok: led is off" in b.say("！ pin led off")[0]
    assert "command not found" in b.say("!")[0]
    messages = b.say("我做了什麼", [reply("好")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system"] + ["user"] * 4, messages
    assert messages[1]["content"] == "(I ran this command myself)\n$ pin led on\nok: led is on", messages[1]
    yield "commands of the user"

    # Rules really run: QEMU always reports 25 degrees
    b.say("! rule led on temp -gt 20 off temp -lt 15")
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "function led_rule: running, every 100 ms" in out, out
    b.say("! rule led on temp -lt 20 off temp -gt 22")
    time.sleep(0.3)
    assert "led (GPIO8): off" in b.say("/status")[0]
    b.say("! pin led blink 50")
    time.sleep(0.5)
    runs = int(re.search(r"function led_rule: running, every 50 ms, (\d+) runs", b.say("/status")[0])[1])
    assert runs >= 8, runs
    b.say("! kill led_rule")
    yield "rules"

    # Notifications: shown at once, above the line that is being typed, and told to the LLM once
    out, req = b.say("超過 20 度告訴我", [call("notify temp -gt 20"), reply("好")])
    assert outputs(req[1]) == ["ok: function temp_gt_20 is running every 1000 ms: it tells the user when temp > 20"], req[1]
    b.send("開")
    b.wait(r"\[通知\] temp_gt_20：25\n> 開")
    messages = b.say("燈", [reply("好")])[1][0]["messages"]
    assert re.search(r"\nnew: temp_gt_20 notified the user: 25, 1 times, the last \d+ s ago\]\n\n開燈$", messages[-1]["content"]), messages[-1]
    time.sleep(2.5)  # still above the limit: not again
    assert b.say("嗨", [reply("嗨")])[1][0]["messages"][-1]["content"].count("new:") == 0 and b.log.count("[通知]") == 1
    b.say("! kill temp_gt_20")
    for c, name in (("temp -lt 30", "temp_lt_30"), ("temp -ge -5", "temp_gt_minus_6")):
        assert f"{name} is running" in b.say(f"! notify {c}")[0], c
        b.wait(rf"\[通知\] {name}：25\n> ")
        b.say(f"! kill {name}")
    for c, e in (("temp -gt 99", "temp_gt_99 is running"), ("temp", "error: "), ("temp > 5", "error: notify needs one limit"),
                 ("hum -gt 5", "error: there is no input 'hum'")):
        assert e in b.say(f"! notify {c}")[0], c
    b.say("! kill temp_gt_99")
    # A program that reports all the time does not flood the screen
    b.say("/clear")
    b.say("! man asm")
    before = b.log.count("[通知]")
    b.say("一直說", [call(load(".func noisy\n.period 10\nlw a0, ctx.s0\naddi a0, a0, 1\nsw a0, ctx.s0\ncall notify\nret")),
                    call(load(".func broken\n.period 100\nfail 7")), reply("好")], ["y", "y"])
    b.wait(r"\[通知\] broken 連續失敗，已停用（錯誤碼 7）\n> ")
    time.sleep(1)
    content = b.say("怎麼了", [reply("好")])[1][0]["messages"][-1]["content"]
    assert "\nnew: broken was stopped after failures, last code 7, 1 times" in content and "function broken: disabled" in content, content
    assert int(re.search(r"new: noisy notified the user: \d+, (\d+) times", content)[1]) > 50, content
    assert b.log.count("[通知] noisy") == 1 and b.log.count("[通知]") == before + 2, b.log[-800:]
    b.say("! kill noisy")
    b.say("! kill broken")
    # Shown at once for a new program with the same name, but nothing old after its end
    b.say("! notify temp -lt 30")
    b.wait(r"\[通知\] temp_lt_30：25\n> ")
    b.say("! kill temp_lt_30")
    time.sleep(8)
    assert b.log.count("[通知] noisy") == 1 and "通知" not in b.say("/status")[0], b.log[-800:]
    yield "notifications"

    # Without the manual, nothing is loaded and nobody is asked. The rest of the answer was
    # written without it as well.
    b.say("/clear")
    out, req = b.say("計數", [call(load(COUNTER), load("mov r1")), reply("好"), reply("好")])
    assert "Not loaded yet" in outputs(req[1])[0] and outputs(req[1])[1].startswith("Not run"), req[1]
    assert "hot5" not in out and "沒有更改板子" in out, out
    b.say("/clear")
    out, req = b.say("說明", [call("man asm"), reply("已載入"), reply("好")])
    assert "No program was loaded" in req[2]["messages"][-1]["content"] and "沒有載入程式" in out, out
    manual = outputs(req[1])[0]
    assert "\ncall pin_set - a0 = pin" in manual and "\ncall i2c_read - a0 = device address" in manual, manual
    assert "ASSEMBLY MANUAL" in manual and "沒有更改板子" in out, req[1]
    yield "assembly manual"

    # The error goes back to the LLM without asking the user
    out, req = b.say("計數", [call(load(BAD)), call(load(COUNTER)), reply("完成")], ["y"])
    assert 'line 3 "lw t0, ctx.nope": NAME: unknown name \'ctx.nope\'' in outputs(req[1])[0], req[1]
    assert outputs(req[2])[0].endswith("ok: function count is running every 10 ms"), req[2]
    assert "函式 count，每 10 ms" in out and "控制腳位：無" in out and COUNTER in out, out
    assert "function count: running" in b.say("/status")[0]
    b.say("! kill count")
    # Nothing after a refusal, not even another request
    out, _ = b.say("計數", [call(load(COUNTER), "pin led on")], ["n"])
    assert "已取消。想怎麼改？" in out and "led is on" not in out and "沒有更改" not in out, out
    req = b.say("算了", [reply("好")])[1]
    assert [m["content"] for m in req[0]["messages"]][-4:-1] == [
        "The user refused.", "Not run, because of the result before.", "已取消。想怎麼改？"], req
    out = b.say("/status")[0]
    assert "no functions" in out and "led (GPIO8): off" in out, out
    yield "load: correction, permission, refusal"

    # The example of the manual must be valid. Unusual forms of the command
    example = manual.split("otherwise off:\n")[1].split("\n\n")[0].strip()
    assert "nothing is loaded yet" in manual.split(example)[1], manual
    assert example.startswith(".func hot5") and example.endswith("ret"), example
    ok = "ok: function hot5 is running every 1000 ms"
    for text in (load(example), f"load <<'END'\n{example}\n  END\n", f"load <<EOF\n{example}",
                 f"load <<EOF\n\n# hot\n{example}\nEOF\nstatus"):
        out, req = b.say("連續", [call(text), reply("好")], ["y"])
        assert ok in outputs(req[1])[0] and "控制腳位：led（GPIO8）" in out, (text, req[1])
    out, req = b.say("換", [call(f"kill hot5\n{load(COUNTER)}\nkill count"), reply("好")], ["y"])
    assert [o[:9] for o in outputs(req[1])[0].split("\n")] == ["ok: hot5 ", "ok: funct", "ok: count"], req[1]
    out, req = b.say("空的", [call("load <<EOF\nEOF"), call("load"), reply("好"), reply("好")])
    assert all("error: no program" in outputs(r)[0] for r in req[1:3]), req
    yield "unusual forms of load"

    # Without .period: runs once, returns a result, and nothing stays loaded
    once = "load <<EOF\n.func read\nlw t0, ctx.temp\nsw t0, ctx.s1\nli a0, led\nli a1, 1\ncall pin_set\nret\nEOF"
    out, req = b.say("讀", [call(once), reply("25")], ["y"])
    assert outputs(req[1]) == ["ok: read ran once, result: s0=0 s1=25"] and "只執行一次" in out, (out, req[1])
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "no functions" in out, out
    out, req = b.say("壞", [call("load <<EOF\n.func x\nfail 7\nEOF"), reply("好"), reply("好")], ["y"])
    assert outputs(req[1]) == ["error: x ran once and stopped with fail 7"], req[1]
    # It may not touch the pins of a running function, nor replace one with its name
    b.say("! pin led blink")
    out, req = b.say("讀", [call(once, once.replace("read", "led_rule").replace("call pin_set\n", "")), reply("好")], ["y"])
    assert "GPIO_BUSY" in outputs(req[1])[0] and "led_rule ran once" in outputs(req[1])[1], req[1]
    assert "function led_rule: running" in b.say("/status")[0]
    b.say("! kill led_rule")
    yield "programs that run once"

    # The simulated EEPROM, first with commands and then with a program
    out, req = b.say("找", [call("i2c scan"), call(
        "i2c write 50 4 92 34 56\nsleep 0.1\ni2c read 50 4 3", "i2c write 0x50 0x05\ni2c direct_read 50 2\ni2c read 50 6"),
        reply("好")])
    assert outputs(req[1]) == ["1 device found: 50"], req[1]
    assert outputs(req[2]) == [
        "ok: device 50, register 04: wrote 3 bytes: 92 34 56\nok: waited 100 ms\n92 34 56\ndecimal: 146 52 86",
        "ok: device 50, register 05: sent without data\n34 56\ndecimal: 13398 if the high byte is first, "
        "22068 if the low byte is first\n56\ndecimal: 86"], req[2]
    # It may not be ready yet, so the same command may be tried again
    absent = call("i2c read 51 0 1")
    out, req = b.say("讀", [absent, absent, absent, reply("好"), reply("好")])
    assert all(outputs(x)[0] == "error: device 51 does not answer" for x in req[1:4]), req[-1]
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
    out, req = b.say("寫", [call(load(EEPROM)), reply("好")], ["y"])
    assert outputs(req[1]) == [f"ok: eeprom ran once, result: s0=0 s1={0x923456} s2={0x3456} s3=-1 s4=-1 s5=-1"], req[1]
    b.say("! i2c write 50 40 01 2c ff fe 85")
    for args, expected in {
            "40 2": "01 2c\ndecimal: 300 if the high byte is first, 11265 if the low byte is first",
            "42 2": "ff fe\ndecimal: 65534 (signed -2) if the high byte is first, 65279 (signed -257) if the low byte is first",
            "44": "85\ndecimal: 133 (signed -123)", "41": "2c\ndecimal: 44",
            "40 3": "01 2c ff\ndecimal: 1 44 255"}.items():
        assert b.say(f"! i2c read 50 {args}")[0].endswith("\n" + expected), (args, expected)
    assert "decimal" not in b.say("! i2c read 50 40 9")[0]
    assert "ok: device 50, register 0040: wrote 1 byte: 07" in b.say("! i2c write 50 0040 7")[0]
    yield "I2C"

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
    out, req = b.say("計數", [call(load(BAD)), call(load(BAD)), call(load(BAD), "pin led on")])
    assert "exactly the same" in outputs(req[2])[0] and "一直重複" in out, out
    assert "led is on" not in out and "沒有更改板子" in out, out
    messages = b.say("改用 ctx.s0", [reply("好")])[1][0]["messages"]
    assert "一直重複" in messages[-2]["content"] and "ctx.nope" in json.dumps(messages), messages
    # Not a mistake if something changed in between
    b.say("! pin led blink")
    out, req = b.say("關燈", [call("pin led off"), call("kill led_rule", "pin led off"), reply("好")])
    assert outputs(req[2]) == ["ok: led_rule removed, its pins are off",
                               "ok: led is off"], req[2]
    # Announced, but not done: reminded, and again after the next command, but not twice in a row
    b.say("/clear")
    out, req = b.say("計數", [call("man asm"), reply("已載入"), call(load(BAD)), reply("修正了"), call(load(COUNTER)), reply("完成")], ["y"])
    assert "沒有載入程式" in out and "沒有再試" in out and "count is running" in outputs(req[5])[0], out
    b.say("! kill count")
    out, req = b.say("計數", [call(load(BAD)), reply("我來修正程式"), call(load(COUNTER)), reply("完成")], ["y"])
    assert "last command failed" in req[2]["messages"][-1]["content"] and "count is running" in outputs(req[3])[0], req
    b.say("! kill count")
    out, req = b.say("計數", [call(load(BAD)), reply("我來修正程式"), reply("沒有完成")])
    assert out.count("沒有再試") == 1 and "沒有完成" in out and "沒有更改板子" in out, out
    yield "repeated mistakes"

    # /debug shows only new messages, the reasoning and the untouched answer
    assert "用法" in b.say("/debug")[0]
    b.say("/debug on")
    first = json.loads(call("pin led off", text="好的"))
    first["usage"] = {"prompt_tokens": 12, "completion_tokens": 34}
    first["choices"][0]["message"]["reasoning_content"] = "想一想"
    first = json.dumps(first)
    out, _ = b.say("關燈", [first, reply("好")])
    for part in ("--- 送出 ---\n[temp: 25 C\n", "]\n\n關燈\n", "--- 思考 ---\n想一想\n",
                 "--- 回答 ---\n好的\n--- 指令 ---\npin led off\n", "輸入 12、輸出 34 tokens，結束原因 tool_calls",
                 "--- 送出 ---\nok: led is off\n"):
        assert out.count(part) == 1, (part, out)
    b.say("/debug raw")
    out, _ = b.say("嗨", [reply("嗨")])
    sent = json.loads(re.search(r"--- 送出 ---\n(.*?)\n", out)[1])
    assert sent["messages"][0]["role"] == "system" and '--- 收到 ---\n{"choices"' in out, out
    b.say("/debug off")
    assert "---" not in b.say("嗨", [reply("嗨")])[0]
    yield "/debug"

    # Failures must not leave half a turn behind
    b.say("/clear")  # so that no old turns are dropped while counting
    before = len(b.say("嗨", [reply("嗨")])[1][0]["messages"])
    out, _ = b.say("壞掉", ["", reply("嗨")])
    assert "連線中斷" in out and "2 秒後重試（1/3）" in out and "嗨" in out, out
    before += 2
    assert "3/3" in b.say("壞掉", ["", "", "", ""])[0]
    out, _ = b.say("壞掉", [CANCEL])
    assert "已取消。板子沒有變更" in out, out
    assert "看不懂" in b.say("壞掉", ['{"error":"x"}'])[0]
    assert "看不懂" in b.say("壞掉", ["<html>"])[0]
    assert "太長" in b.say("壞掉", [reply("x" * 45000)])[0]
    out, req = b.say("壞掉", [reply(""), reply("")])
    assert out.count("沒有回答") == 2 and "請換個說法" in out, out
    assert "was empty" in req[1]["messages"][-1]["content"]
    # A cut off answer: not even its complete calls are executed
    cut_off = call("pin led on", "load <<EOF\n.fu", reason="length")
    out, req = b.say("壞掉", [cut_off, cut_off])
    assert "截斷" in out and "led is on" not in out and "cut off" in req[1]["messages"][-1]["content"], out
    assert "led (GPIO8): off" in b.say("/status")[0]
    b.say("壞掉", [call("status"), "{}"])
    out, req = b.say("嗨", [reply("<think>想想\n</think>\n\n好了")])
    assert "想想" not in out and "好了" in out
    assert len(req[0]["messages"]) == before + 2, "failed turns must be dropped"
    # Limit of rounds: a report without tools, or stop
    status = call("status")
    out, req = b.say("一直試", [status] * 19 + [reply("沒有完成")])
    assert "last step" in req[-1]["messages"][-1]["content"] and "沒有完成" in out, out
    b.say("/clear")
    out, _ = b.say("一直試", [status] * 19 + [call("pin led on")])
    assert "已嘗試 20 次" in out and "led is on" not in out and "板子沒有變更" in out, out
    # What was done is remembered, although the turn failed
    out, _ = b.say("開燈", [call("pin led on"), CANCEL])
    assert "已取消。先前成功的動作仍然有效" in out, out
    messages = b.say("剛剛做了什麼", [reply("開燈")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "tool", "assistant", "user"]
    assert messages[3]["content"] == "ok: led is on"
    assert messages[4]["content"].startswith("(Stopped here"), messages[4]
    b.say("關燈", [call("pin led off"), reply("好")])
    yield "failures, reasoning text, round limit"

    # Editing: backspace over Chinese, arrow keys, Ctrl-C, CR LF
    line = "關燈".encode() + b"\x7f\x7f" + "開x".encode() + b"\x08\x1b[D\x1b[3~" + "燈".encode()
    req = b.say(line, [reply("好")])[1]
    assert req[0]["messages"][-1]["content"].endswith("]\n\n開燈"), req[0]["messages"][-1]
    b.send("不要送出".encode() + b"\x03")
    b.wait(r"\^C\n> ")
    b.send(b"/clear\r\n")
    b.wait(r"已清除\n> ")
    assert len(b.say("嗨", [reply("嗨")])[1][0]["messages"]) == 2
    yield "line editing, /clear"

    # The oldest turns are dropped when the memory is full
    count = 0
    for i in range(14):
        messages = b.say(f"第 {i} 句", [reply(f"答 {i} " + "長" * 700)])[1][0]["messages"]
        assert messages[1]["role"] == "user" and messages[-1]["content"].endswith(f"\n第 {i} 句")
        count = len(messages)
    assert 6 < count < 28, count
    yield f"long conversation, {count} messages kept"

    # What is remembered is part of every request, also after /clear
    b.say("/clear")
    _, req = b.say("記住", [call("remember", "forget nope"),
                            call("remember x"), call('remember "two words"'), call("remember much " + "x" * 201),
                            call("remember " + "n" * 16 + " x"),
                            call("remember sht31 at 0x44, it's 2400 then \"direct_read\" 6",
                                 'remember EE: "at 50"', "remember"), reply("好")])
    out = [o for r in req[1:] for o in outputs(r)]
    assert out[0] == "nothing is remembered" and out[1].startswith("error: there is no nope"), out
    assert "0 bytes" in out[2] and "usage: remember [NAME TEXT]" in out[2], out
    assert "not a name" in out[3] and "201 bytes" in out[4] and "not a name" in out[5], out
    assert out[6] == "ok: remembered sht31: at 0x44, it's 2400 then \"direct_read\" 6", out
    assert out[7] == "ok: remembered EE: at 50" and out[8].endswith("6\nEE: at 50"), out
    assert "wanted you to remember" not in req[0]["messages"][0]["content"]
    b.say("/clear")
    b.say("! remember ee 位址 50")
    system = b.say("嗨", [reply("嗨")])[1][0]["messages"][0]["content"]
    assert "- ee: 位址 50\n" in system and "EE" not in system and "- sht31: at 0x44" in system, system
    # The oldest is forgotten; remembering it again makes it new
    for i in range(6):
        assert "forgotten" not in b.say(f"! remember n{i} x{i}")[0]
    assert "forgotten" not in b.say("! remember SHT31 y")[0]
    assert "forgotten. Tell the user: ee: 位址 50" in b.say("! remember n6 x")[0]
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
    out, _ = b.say("太多", [call("pin led on"), call("man asm"), call(*["man asm"] * 12)])
    assert "放不下" in out and "先前成功的動作仍然有效" in out, out
    messages = b.say("嗨", [reply("嗨")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "user"], messages
    yield "a turn that is too long"


def main():
    board = Board(sys.argv[1])
    try:
        for name in test(board):
            print(f"[PASS] {name}", flush=True)
    except AssertionError as e:
        print(f"[FAIL] {e}\n--- last output ---\n{board.log[-1500:]}")
        return 1
    finally:
        board.proc.kill()
    print("CHAT TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
