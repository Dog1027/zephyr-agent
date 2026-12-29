#!/usr/bin/env python3
"""Chats with the firmware in QEMU while playing the LLM with scripted answers."""

import codecs
import json
import os
import re
import select
import subprocess
import sys
import time

from run import find_qemu

TIMEOUT = 20  # seconds per step
CANCEL = b"\x03"  # instead of an answer: Ctrl-C while waiting


class Board:
    def __init__(self, elf):
        self.proc = subprocess.Popen(
            [find_qemu(), "-nographic", "-machine", "virt", "-bios", "none", "-m", "256",
             "-kernel", elf], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.decoder = codecs.getincrementaldecoder("utf-8")("replace")
        self.buf = ""
        self.log = ""

    def wait(self, *patterns):
        """Consumes output up to the first match of any pattern. Returns (index, match, before)"""
        end = time.time() + TIMEOUT
        while True:
            hits = [(m.start(), i, m) for i, p in enumerate(patterns)
                    for m in [re.search(p, self.buf, re.S)] if m]
            if hits:
                start, i, m = min(hits, key=lambda h: h[:2])
                before, self.buf = self.buf[:start], self.buf[m.end():]
                return i, m, before
            if not select.select([self.proc.stdout], [], [], max(0, end - time.time()))[0]:
                raise AssertionError(f"timeout waiting for {patterns}, got: {self.buf[-600:]!r}")
            data = os.read(self.proc.stdout.fileno(), 65536)
            if not data:
                raise AssertionError("QEMU stopped")
            text = self.decoder.decode(data).replace("\r", "")
            self.buf += text
            self.log += text

    def send(self, data):
        self.proc.stdin.write(data if isinstance(data, bytes) else data.encode())
        self.proc.stdin.flush()

    def say(self, line, llm=(), user=()):
        """Sends a line and plays LLM and user until the next prompt. Returns (output, requests)"""
        llm, user, out, requests = list(llm), list(user), "", []
        self.send((line if isinstance(line, bytes) else line.encode()) + b"\r")
        while True:
            i, m, before = self.wait(r"@@LLM (\S+) (\d+)\n(.*?)\n@@END\n", r"\(y/n\) ",
                                     r"(?:^|\n)> ")
            out += before
            if i == 0:
                path, length, body = m.groups()
                assert len(body.encode()) == int(length), "Content-Length is wrong"
                requests.append(json.loads(body) if body else path)
                assert llm, f"unexpected request to the LLM after: {out[-300:]}"
                body = llm.pop(0)
                if body == CANCEL:
                    self.send(body)
                    continue
                body = body.encode()
                self.send(f"{len(body)}\n".encode() + body)
            elif i == 1:
                assert user, f"unexpected question: {out[-300:]}"
                self.send(user.pop(0) + "\r")
            else:
                assert not llm and not user, f"not used: {llm} {user}, output: {out}"
                return out, requests


def reply(text, reason="stop"):
    return json.dumps({"choices": [{"finish_reason": reason, "message": {"role": "assistant", "content": text}}]})


def call(*calls, before="", after=""):
    lines = ["CALL " + json.dumps({"name": n, "arguments": a}, ensure_ascii=False) for n, a in calls]
    return reply(before + "\n".join(lines) + after)


def last_results(request):
    out = []
    for m in reversed(request["messages"]):
        if not m["content"].startswith("RESULT "):
            break
        out.insert(0, m["content"].split(": ", 1)[1])
    return out


COUNTER = ".func count\n.period 10\nlw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret\n"
BAD = ".func count\n.period 10\nlw t0, ctx.nope\nret\n"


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
    assert "Never ask for permission to use a tool" in body["messages"][0]["content"]
    # Pins from the devicetree
    for line in ("- led: On-board LED. GPIO8, bit value 0x100, on = GPIO_OUT_W1TC, off = GPIO_OUT_W1TS\n",
                 '- water_pump: Pump for the "tank". GPIO5, bit value 0x20, on = GPIO_OUT_W1TS, '
                 "off = GPIO_OUT_W1TC. The firmware asks the user before switching it on\n"):
        assert line in body["messages"][0]["content"], line
    tools, _ = json.JSONDecoder().raw_decode(
        body["messages"][0]["content"].split("Definitions:\n")[1])
    assert [t["name"] for t in tools] == [
        "get_status", "set_pin", "add_rule", "load_function", "remove_function"]
    yield "request format, model selection"

    # One-time action
    out, req = b.say("開燈", [call(("set_pin", {"pin": "led", "on": True})), reply("已開燈")])
    assert "已開燈" in out and "沒有操作" not in out and last_results(req[1]) == ["ok: led is on"], req[1]
    assert [m["role"] for m in req[1]["messages"]][-3:] == ["user", "assistant", "user"]
    assert req[1]["messages"][-1]["content"] == "RESULT set_pin: ok: led is on"
    assert "pin led (GPIO8): on" in b.say("/status")[0]
    out, req = b.say("關燈", [call(("set_pin", {"pin": "GPIO8", "on": "false"})), reply("好")])
    assert last_results(req[1]) == ["ok: led is off"]
    assert "pin led (GPIO8): off" in b.say("/status")[0]
    yield "set_pin"

    # A pin with "confirm": the user is asked to switch it on, by any tool, but not off
    pump = {"pin": "water_pump", "on": True}
    out, req = b.say("抽水", [call(("set_pin", pump))], ["n"])
    assert "即將開啟 water_pump（GPIO5）" in out and "water_pump (GPIO5): off" in b.say("/status")[0], out
    out, req = b.say("抽水", [call(("set_pin", pump)), reply("好")], ["y"])
    assert last_results(req[1]) == ["ok: water_pump is on"]
    assert "water_pump (GPIO5): on" in b.say("/status")[0] and "led (GPIO8): off" in b.say("/status")[0]
    b.say("停", [call(("set_pin", {**pump, "on": False})), reply("好")])
    assert "water_pump (GPIO5): off" in b.say("/status")[0]
    out, _ = b.say("閃", [call(("add_rule", {"type": "blink", "name": "p", "pin": "water_pump"}))], ["n"])
    assert "控制腳位：water_pump（GPIO5）" in out and "no functions" in b.say("/status")[0], out
    yield "pin that needs confirmation"

    # Rule: QEMU always reports 25 degrees
    rule = {"type": "above", "name": "hot", "pin": "led", "input": "temp", "on_value": 20,
            "off_value": 15}
    out, req = b.say("超過 20 度開燈", [call(("add_rule", rule)), reply("好")])
    assert last_results(req[1]) == ["ok: function hot is running every 100 ms: "
                                    "led on when temp > 20, off when temp < 15"]
    time.sleep(0.3)
    out = b.say("/status")[0]
    assert "led (GPIO8): on" in out and "function hot: running, every 100 ms" in out, out
    # The pin is taken now
    out, req = b.say("關燈", [call(("set_pin", {"pin": "led", "on": False})), reply("被占用")])
    assert "used by function hot" in last_results(req[1])[0]
    # Replace: 25 is not below 20, and above 22 switches off
    rule.update(type="below", on_value=20, off_value=22)
    b.say("改成低於 20 度", [call(("add_rule", rule)), reply("好")])
    time.sleep(0.3)
    assert "led (GPIO8): off" in b.say("/status")[0]
    # Errors, several calls in one response
    out, req = b.say("x", [call(
        ("add_rule", {**rule, "off_value": 10}), ("add_rule", {**rule, "pin": "fan"}),
        ("add_rule", {**rule, "input": "humidity"}), ("add_rule", {**rule, "name": "a b"}),
        ("add_rule", {**rule, "period_ms": 15}), ("remove_function", {"name": "nope"}),
        ("remove_function", {"name": "hot"}), ("magic", {})), reply("好")])
    parts = ["must be higher", "unknown pin. Available: led", "unknown input. Available: time_ms temp",
             "name must be", 'line 2 ".period 15": RANGE', "no function", "ok: hot removed", "unknown tool"]
    results = last_results(req[1])
    assert len(results) == len(parts), results
    for text, part in zip(results, parts):
        assert part in text, (part, text)
    yield "add_rule, errors, several calls at once"

    b.say("閃爍", [call(("add_rule", {"type": "blink", "name": "b", "pin": "led",
                                     "period_ms": 50})), reply("好")])
    time.sleep(0.5)
    runs = int(re.search(r"function b: running, every 50 ms, (\d+) runs", b.say("/status")[0])[1])
    assert runs >= 8, runs
    assert "已移除" in b.say("/remove b")[0] and "沒有這個" in b.say("/remove b")[0]
    yield "blink"

    # Own function: the error goes back to the LLM without asking the user
    bad = {"source": BAD, "description": "每 10 ms 計數"}
    good = {"source": COUNTER, "description": "每 10 ms 計數"}
    out, req = b.say("計數", [call(("load_function", bad)),
                             call(("load_function", good)), reply("完成")], ["y"])
    assert 'line 3 "lw t0, ctx.nope": NAME: unknown name \'ctx.nope\'' in last_results(req[1])[0], req[1]
    assert last_results(req[2]) == ["ok: function count is running every 10 ms"]
    assert "函式 count，每 10 ms" in out and "控制腳位：無" in out and "說明：每 10 ms 計數" in out, out
    assert "function count: running" in b.say("/status")[0]
    b.say("/remove count")
    out, req = b.say("計數", [call(("load_function", good), ("set_pin", {"pin": "led", "on": True}))], ["n"])
    # Nothing after a refusal, not even another request
    assert "已取消。想怎麼改？" in out and "[set_pin]" not in out and "沒有操作" not in out, out
    assert "led (GPIO8): off" in b.say("/status")[0]
    req = b.say("算了", [reply("好")])[1]
    assert [m["content"] for m in req[0]["messages"]][-3:-1] == [
        "RESULT load_function: The user refused.", "已取消。想怎麼改？"], req
    assert "no functions" in b.say("/status")[0]
    yield "load_function: correction, permission, refusal"

    # The example of the prompt must be valid
    example = req[0]["messages"][0]["content"].split("otherwise off:\n")[1].split("\n\n")[0]
    assert example.startswith(".func hot5") and example.endswith("ret"), example
    out, req = b.say("連續", [call(("load_function", {"source": example, "description": "連續 5 次"})),
                            reply("好")], ["y"])
    assert last_results(req[1]) == ["ok: function hot5 is running every 1000 ms"], req[1]
    assert "控制腳位：led（GPIO8）" in out and "說明：連續 5 次" in out, out
    b.say("/remove hot5")
    yield "example of the prompt"

    # A program shown without a CALL is handled like one: checked, and the user decides
    shown = "我寫好了：\n\n```assembly\n" + example + "\n```\n請確認是否要載入？"
    out, req = b.say("連續", [reply(shown.replace("li t4, 5", "li t7, 5")), reply(shown), reply("好")], ["y"])
    assert 'li t7, 5": REG: \'t7\' does not exist' in last_results(req[1])[0], req[1]
    assert last_results(req[2]) == ["ok: function hot5 is running every 1000 ms"], req[2]
    assert "請確認是否要載入？" in out and "控制腳位：led" in out, out
    b.say("/remove hot5")
    out, _ = b.say("連續", [reply(example)], ["n"])
    assert "已取消。想怎麼改？" in out and "no functions" in b.say("/status")[0], out
    # Not complete: only shown
    out, req = b.say("範例", [reply("像這樣：\n.func hot5\n…")])
    assert "[load_function]" not in out and "沒有操作板子" in out, out
    yield "program without CALL"

    # The same mistake again: not tried, then stopped, but remembered for a hint of the user
    out, req = b.say("計數", [call(("load_function", bad)),
                             call(("load_function", {**bad, "description": "other"})),
                             call(("load_function", bad), ("set_pin", {"pin": "led", "on": True}))])
    assert "exactly the same" in last_results(req[2])[0] and "一直重複" in out, out
    assert "[set_pin]" not in out and "沒有操作板子" in out, out
    messages = b.say("改用 ctx.s0", [reply("好")])[1][0]["messages"]
    assert "一直重複" in messages[-2]["content"] and "ctx.nope" in messages[-3]["content"] + messages[-7]["content"]
    # Not a mistake if something changed in between
    rule = {"type": "blink", "name": "b", "pin": "led"}
    off = ("set_pin", {"pin": "led", "on": False})
    b.say("閃", [call(("add_rule", rule)), reply("好")])
    out, req = b.say("關燈", [call(off), call(("remove_function", {"name": "b"}), off), reply("好")])
    assert last_results(req[2]) == ["ok: b removed, its pins are off", "ok: led is off"], req[2]
    yield "repeated mistakes"

    # Text around calls, invented results, invalid JSON, line breaks inside strings
    out, req = b.say("狀態", [call(("remove_function", {"name": "a"}), before="我看看\n",
                                 after="\nRESULT ok\nCALL {\"name\":\"magic\"}\n完成了"), reply("好")])
    assert "我看看" in out and "完成了" not in out and "magic" not in out, out
    assert last_results(req[1]) == ["error: no function with this name"]
    assert "RESULT" not in req[1]["messages"][-2]["content"]
    out, req = b.say("狀態", [reply('CALL {"name": "set_pin", \nCALL oops'), reply("好")])
    assert all("valid JSON" in r for r in last_results(req[1])) and last_results(req[1]), req[1]
    raw = 'CALL {"name":"load_function","arguments":{"description":"d","source":"' + COUNTER + '"}}'
    out, req = b.say("計數", [reply(raw), reply("好")], ["y"])
    assert last_results(req[1]) == ["ok: function count is running every 10 ms"], req[1]
    b.say("/remove count")
    yield "calls in unusual text"

    # /debug shows only new messages, the reasoning and the untouched answer
    assert "用法" in b.say("/debug")[0]
    b.say("/debug on")
    first = json.dumps({"usage": {"prompt_tokens": 12, "completion_tokens": 34}, "choices": [
        {"finish_reason": "stop", "message": {"reasoning_content": "想一想", "content":
            'CALL {"name":"set_pin","arguments":{"pin":"led","on":false}}\nRESULT ok'}}]})
    out, _ = b.say("關燈", [first, reply("好")])
    for part in ("--- 送出 ---\n[temp: 25 C\n", "]\n\n關燈\n", "--- 思考 ---\n想一想\n",
                 "--- 回答 ---\nCALL {", "\nRESULT ok\n", "輸入 12、輸出 34 tokens，結束原因 stop",
                 "--- 送出 ---\nRESULT set_pin: ok: led is off\n"):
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
    cut_off = reply('CALL {"name":"set_pin","arguments":{"pin":"led","on":true}}\nCALL {"na', "length")
    out, req = b.say("壞掉", [cut_off, cut_off])
    assert "截斷" in out and "[set_pin]" not in out and "cut off" in req[1]["messages"][-1]["content"], out
    assert "led (GPIO8): off" in b.say("/status")[0]
    b.say("壞掉", [call(("get_status", {})), "{}"])
    out, req = b.say("嗨", [reply("<think>想想\n</think>\n\n好了")])
    assert "想想" not in out and "好了" in out
    assert len(req[0]["messages"]) == before + 2, "failed turns must be dropped"
    # Limit of rounds: a report without tools, or stop
    status = call(("get_status", {}))
    out, req = b.say("一直試", [status] * 9 + [reply("沒有完成")])
    assert "last step" in req[-1]["messages"][-1]["content"] and "沒有完成" in out, out
    b.say("/clear")
    out, _ = b.say("一直試", [status] * 9 + [call(("set_pin", {"pin": "led", "on": True}))])
    assert "已嘗試 10 次" in out and "[set_pin]" not in out and "板子沒有變更" in out, out
    # What was done is remembered, although the turn failed
    led = call(("set_pin", {"pin": "led", "on": True}))
    out, _ = b.say("開燈", [led, CANCEL])
    assert "已取消。先前成功的動作仍然有效" in out, out
    messages = b.say("剛剛做了什麼", [reply("開燈")])[1][0]["messages"]
    assert [m["role"] for m in messages] == ["system", "user", "assistant", "user", "assistant", "user"]
    assert messages[3]["content"] == "RESULT set_pin: ok: led is on"
    assert messages[4]["content"].startswith("(Stopped here"), messages[4]
    b.say("關燈", [call(("set_pin", {"pin": "led", "on": False})), reply("好")])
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
