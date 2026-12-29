#!/usr/bin/env python3
"""Chats with the firmware in QEMU while playing the LLM with scripted answers."""

import json
import re
import sys
import time

from board import CANCEL, Board, reply


def outputs(request):
    """The output of the last commands, each after its command line"""
    out = []
    for m in reversed(request["messages"]):
        if m["role"] != "user" or not m["content"].startswith("$"):
            break
        out.insert(0, m["content"])
    return out


def load(program):
    return f"$ func load <<END\n{program}\nEND"


COUNTER = ".func count\n.period 10\nlw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret"
BAD = ".func count\n.period 10\nlw t0, ctx.nope\nret"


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
    assert "你好！需要什麼？\n（這次沒有操作板子）" in out, out
    body = req[0]
    assert body["model"] == "qwen3:4b" and body["stream"] is False
    assert [m["role"] for m in body["messages"]] == ["system", "user"]
    assert body["messages"][1]["content"].startswith("[temp: 25 C\n")
    assert body["messages"][1]["content"].endswith("off\nno functions loaded]\n\n你好")
    assert "Never ask for permission to run a command" in body["messages"][0]["content"]
    # Pins from the devicetree
    for line in ("- led: On-board LED. GPIO8, bit value 0x100, on = GPIO_OUT_W1TC, off = GPIO_OUT_W1TS\n",
                 '- water_pump: Pump for the "tank". GPIO5, bit value 0x20, on = GPIO_OUT_W1TS, '
                 "off = GPIO_OUT_W1TC. The firmware asks the user before switching it on\n"):
        assert line in body["messages"][0]["content"], line
    # The manual is only sent on request
    system = body["messages"][0]["content"]
    assert "Inputs: temp (chip temperature, degrees Celsius), time_ms (uptime)." in system, system
    assert "func load <<END - " in system and "help asm  - " in system and "t0-t6" not in system, system
    yield "request format, model selection"

    # One-time action, with output that the LLM made up
    out, req = b.say("開燈", [reply("好\n$ pin led on\nok: led is on\n燈開了"), reply("已開燈")])
    assert outputs(req[1]) == ["$ pin led on\nok: led is on"] and "燈開了" not in out, out
    assert "已開燈" in out and "沒有操作" not in out
    assert [m["role"] for m in req[1]["messages"]][-3:] == ["user", "assistant", "user"]
    assert req[1]["messages"][-2]["content"] == "好\n$ pin led on", req[1]
    assert "pin led (GPIO8): on" in b.say("/status")[0]
    b.say("關燈", [reply("$ pin GPIO8 off"), reply("好")])
    assert "pin led (GPIO8): off" in b.say("/status")[0]
    yield "pin, invented output"

    # A pin with "confirm": the user is asked to switch it on, by any command, but not off
    out, _ = b.say("抽水", [reply("$ pin water_pump on")], ["n"])
    assert "即將使用 water_pump（GPIO5）" in out and "water_pump (GPIO5): off" in b.say("/status")[0], out
    out, req = b.say("抽水", [reply("$ pin water_pump on"), reply("好")], ["y"])
    assert outputs(req[1]) == ["$ pin water_pump on\nok: water_pump is on"]
    out = b.say("/status")[0]
    assert "water_pump (GPIO5): on" in out and "led (GPIO8): off" in out, out
    b.say("停", [reply("$ pin water_pump off"), reply("好")])
    assert "water_pump (GPIO5): off" in b.say("/status")[0]
    out, _ = b.say("閃", [reply("$ rule water_pump blink")], ["n"])
    assert "已取消" in out and "no functions" in b.say("/status")[0], out
    yield "pin that needs confirmation"

    over, bad = "error: the ranges for on and off overlap", r"error: '[^']*' must be one limit"
    hot = "ok: function led_rule is running every 100 ms: led on when temp > 45, off when temp < 42"
    cases = [
        ("ls -la", "error: no such command. This is not Linux"), ("", "error: no such"),
        ("devmem 0", "error: no such"), ("func", "error: no such"), ("helpx", "error: no such"),
        ("status", "temp: 25 C"), ("status  # look", "temp: 25 C"), ("help", "status  - inputs"),
        ("pin led", "error: pin: wrong parameter count\nusage: pin PIN on|off"), ("pin nope on", "error: there is no pin 'nope', only led water_pump\nusage: pin PIN on|off"),
        ("pin led maybe", "error: 'maybe' must be on or off"), ('pin "led" off', "ok: led is off"),
        ("rule led on temp>45 off temp<42", hot), ("rule led on temp > 45 off temp < 42", hot),
        ("rule led on temp>=46 off temp<=41", hot), ("pin led on", "error: the pin is used by function led_rule"),
        ("rule led on temp>=45 off temp<45", "ok: function led_rule is running every 100 ms: led on when temp > 44, off when temp < 45"),
        ("rule led on temp<10 off temp>20", "ok: function led_rule is running every 100 ms: led on when temp < 10, off when temp > 20"),
        ("rule led on temp>20 off temp<30", over), ("rule led on temp>20 off temp>30", bad),
        ("rule led above 45 off 42", bad), ("rule led on temp>45", bad), ("rule led on temp>4x off temp<2", bad),
        ("rule led on hum>45 off hum<42", "error: there is no input 'hum', only time_ms temp"),
        ("rule led blink", "ok: function led_rule is running every 500 ms: led toggles"),
        ("rule led blink 200", "ok: function led_rule is running every 200 ms: led toggles"),
        ("rule led blink fast", "error: 'fast' must be a number"), ("rule led blink 15", 'error: line 2 ".period 15": RANGE'),
        ("rule temp_led on temp>45 off temp<42", "error: there is no pin 'temp_led', only led water_pump\nusage: rule PIN on"), ("func rm led_rule", "ok: led_rule removed"), ("func rm led_rule", "error: no function"),
    ]
    for i in range(0, len(cases), 5):
        part = cases[i:i + 5]
        out, req = b.say("試試", [reply("\n".join("$ " + c for c, _ in part)), reply("好")])
        r = [o.split("\n", 1)[1] for o in outputs(req[1])]
        for (c, e), x in zip(part, r, strict=True):
            assert x.startswith(e) or re.match(e, x), (c, e, x)
    assert "temp: 25 C" in b.say("$ status")[0] and "no such command" in b.say("$ ls")[0]
    assert "temp: 25 C" in b.say("$ status")[0] and "no such command" in b.say("$ ls")[0]
    yield "all commands"

    # Rules really run: QEMU always reports 25 degrees
    b.say("$ rule led on temp>20 off temp<15")
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "function led_rule: running, every 100 ms" in out, out
    b.say("$ rule led on temp<20 off temp>22")
    time.sleep(0.3)
    assert "led (GPIO8): off" in b.say("/status")[0]
    b.say("$ rule led blink 50")
    time.sleep(0.5)
    runs = int(re.search(r"function led_rule: running, every 50 ms, (\d+) runs", b.say("/status")[0])[1])
    assert runs >= 8, runs
    b.say("$ func rm led_rule")
    yield "rules"

    # Without the manual, nothing is loaded and nobody is asked. The rest of the answer was
    # written without it as well.
    b.say("/clear")
    out, req = b.say("計數", [reply(load(COUNTER) + "\n" + load("mov r1")), reply("好")])
    assert len(outputs(req[1])) == 1 and "Not loaded yet" in outputs(req[1])[0], req[1]
    assert "hot5" not in out and "沒有操作板子" in out, out
    b.say("/clear")
    out, req = b.say("說明", [reply("$ help asm"), reply("好")])
    manual = outputs(req[1])[0]
    assert "ASSEMBLY MANUAL" in manual and "沒有操作板子" in out, req[1]
    yield "assembly manual"

    # The error goes back to the LLM without asking the user
    out, req = b.say("計數", [reply(load(BAD)), reply(load(COUNTER)), reply("完成")], ["y"])
    assert 'line 3 "lw t0, ctx.nope": NAME: unknown name \'ctx.nope\'' in outputs(req[1])[0], req[1]
    assert outputs(req[2])[0].endswith("ok: function count is running every 10 ms"), req[2]
    assert "函式 count，每 10 ms" in out and "控制腳位：無" in out and COUNTER in out, out
    assert "function count: running" in b.say("/status")[0]
    b.say("$ func rm count")
    # Nothing after a refusal, not even another request
    out, _ = b.say("計數", [reply(load(COUNTER) + "\n$ pin led on")], ["n"])
    assert "已取消。想怎麼改？" in out and "led is on" not in out and "沒有操作" not in out, out
    req = b.say("算了", [reply("好")])[1]
    assert [m["content"] for m in req[0]["messages"]][-3:-1] == [
        "$ func load <<END\nThe user refused.", "已取消。想怎麼改？"], req
    out = b.say("/status")[0]
    assert "no functions" in out and "led (GPIO8): off" in out, out
    yield "func load: correction, permission, refusal"

    # The example of the manual must be valid. Unusual forms of the command
    example = manual.split("otherwise off:\n")[1].strip()
    assert example.startswith(".func hot5") and example.endswith("ret"), example
    ok = "ok: function hot5 is running every 1000 ms"
    for text in (load(example), f"```sh\n$ func load <<'EOF'\n{example}\n  EOF\n```",
                 f"$ func load <<END\n{example}\n```\n載入了", f"$ func load <<END\n{example}",
                 f"寫好了：\n\n```assembly\n{example}\n```\n請確認是否要載入？", example):
        out, req = b.say("連續", [reply(text), reply("好")], ["y"])
        assert outputs(req[1])[-1].endswith(ok) and "控制腳位：led（GPIO8）" in out, (text, req[1])
    out, req = b.say("換", [reply(f"$ func rm hot5\n{load(COUNTER)}\n$ func rm count"), reply("好")], ["y"])
    assert [o.split("\n")[1][:9] for o in outputs(req[1])] == ["ok: hot5 ", "ok: funct", "ok: count"], req[1]
    # A program without a command is checked as well, and the user decides
    shown = "```\n" + example + "\n```"
    out, req = b.say("連續", [reply(shown.replace("li t4, 5", "li t7, 5")), reply(shown)], ["n"])
    assert 'li t7, 5": REG: \'t7\' does not exist' in outputs(req[1])[0], req[1]
    assert "已取消。想怎麼改？" in out and "no functions" in b.say("/status")[0], out
    # Not complete: only shown
    out, _ = b.say("範例", [reply("像這樣：\n.func hot5\n…")])
    assert "func load" not in out and "沒有操作板子" in out, out
    out, req = b.say("空的", [reply("$ func load <<END\nEND"), reply("$ func load"), reply("好")])
    assert all("error: no program" in outputs(r)[0] for r in req[1:]), req
    yield "programs in unusual text"

    # The same mistake again: not tried, then stopped, but remembered for a hint of the user
    out, req = b.say("計數", [reply(load(BAD)), reply(load(BAD)), reply(load(BAD) + "\n$ pin led on")])
    assert "exactly the same" in outputs(req[2])[0] and "一直重複" in out, out
    assert "led is on" not in out and "沒有操作板子" in out, out
    messages = b.say("改用 ctx.s0", [reply("好")])[1][0]["messages"]
    assert "一直重複" in messages[-2]["content"] and "ctx.nope" in messages[-7]["content"], messages
    # Not a mistake if something changed in between
    b.say("$ rule led blink")
    out, req = b.say("關燈", [reply("$ pin led off"), reply("$ func rm led_rule\n$ pin led off"), reply("好")])
    assert outputs(req[2]) == ["$ func rm led_rule\nok: led_rule removed, its pins are off",
                               "$ pin led off\nok: led is off"], req[2]
    yield "repeated mistakes"

    # /debug shows only new messages, the reasoning and the untouched answer
    assert "用法" in b.say("/debug")[0]
    b.say("/debug on")
    first = json.dumps({"usage": {"prompt_tokens": 12, "completion_tokens": 34}, "choices": [
        {"finish_reason": "stop", "message": {"reasoning_content": "想一想", "content":
            '$ pin led off\nok: x'}}]})
    out, _ = b.say("關燈", [first, reply("好")])
    for part in ("--- 送出 ---\n[temp: 25 C\n", "]\n\n關燈\n", "--- 思考 ---\n想一想\n",
                 "--- 回答 ---\n$ pin led off\nok: x\n", "輸入 12、輸出 34 tokens，結束原因 stop",
                 "--- 送出 ---\n$ pin led off\nok: led is off\n"):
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
    cut_off = reply("$ pin led on\n$ func lo", "length")
    out, req = b.say("壞掉", [cut_off, cut_off])
    assert "截斷" in out and "led is on" not in out and "cut off" in req[1]["messages"][-1]["content"], out
    assert "led (GPIO8): off" in b.say("/status")[0]
    b.say("壞掉", [reply("$ status"), "{}"])
    out, req = b.say("嗨", [reply("<think>想想\n</think>\n\n好了")])
    assert "想想" not in out and "好了" in out
    assert len(req[0]["messages"]) == before + 2, "failed turns must be dropped"
    # Limit of rounds: a report without tools, or stop
    status = reply("$ status")
    out, req = b.say("一直試", [status] * 9 + [reply("沒有完成")])
    assert "last step" in req[-1]["messages"][-1]["content"] and "沒有完成" in out, out
    b.say("/clear")
    out, _ = b.say("一直試", [status] * 9 + [reply("$ pin led on")])
    assert "已嘗試 10 次" in out and "led is on" not in out and "板子沒有變更" in out, out
    # What was done is remembered, although the turn failed
    out, _ = b.say("開燈", [reply("$ pin led on"), CANCEL])
    assert "已取消。先前成功的動作仍然有效" in out, out
    messages = b.say("剛剛做了什麼", [reply("開燈")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "user", "assistant", "user"]
    assert messages[3]["content"] == "$ pin led on\nok: led is on"
    assert messages[4]["content"].startswith("(Stopped here"), messages[4]
    b.say("關燈", [reply("$ pin led off"), reply("好")])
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
