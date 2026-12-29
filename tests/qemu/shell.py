#!/usr/bin/env python3
"""Like chat.py, for the shell commands of the LLM"""

import sys

from chat import Board, reply

FUNC = ".func count\n.period 10\nlw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret"


def outputs(request):
    out = []
    for m in reversed(request["messages"]):
        if m["role"] != "user" or not m["content"].startswith("$"):
            break
        out.insert(0, m["content"])
    return out


def test(b):
    b.wait(r"輸入 /help 查看說明\n")
    b.wait(r"> ")
    b.say("/model x")
    out, req = b.say("開燈", [reply("好\n$ pin led on\nok: led is on\n燈開了"), reply("已開燈")])
    system = req[0]["messages"][0]["content"]
    assert "CALL" not in system and "func load <<END" in system and "Registers" not in system, system
    assert outputs(req[1]) == ["$ pin led on\nok: led is on"] and "燈開了" not in out, out
    assert req[1]["messages"][-2]["content"] == "好\n$ pin led on", req[1]
    assert "沒有操作" not in out and "pin led (GPIO8): on" in b.say("/status")[0]
    yield "pin, invented output"

    over, bad = "error: the ranges for on and off overlap", "error: rule needs one input"
    hot = "ok: function r is running every 100 ms: led on when temp > 45, off when temp < 42"
    cases = [
        ("ls -la", "error: no such command. This is not Linux"), ("", "error: no such"),
        ("devmem 0", "error: no such"), ("func", "error: no such"), ("helpx", "error: no such"),
        ("status", "temp: 25 C"), ("status  # look", "temp: 25 C"), ("help", "status  - inputs"),
        ("pin led", "error: pin: wrong parameter count"), ("pin nope on", "error: unknown pin"),
        ("pin led maybe", "error: write on or off"), ('pin "led" off', "ok: led is off"),
        ("rule r led on temp>45 off temp<42", hot), ("rule r led on temp > 45 off temp < 42", hot),
        ("rule r led on temp>=46 off temp<=41", hot), ("pin led on", "error: the pin is used by function r"),
        ("rule r led on temp>=45 off temp<45", "ok: function r is running every 100 ms: led on when temp > 44, off when temp < 44"),
        ("rule r led on temp<10 off temp>20", "ok: function r is running every 100 ms: led on when temp < 10, off when temp > 20"),
        ("rule r led on temp>20 off temp<30", over), ("rule r led on temp>20 off temp>30", bad),
        ("rule r led above 45 off 42", bad), ("rule r led on temp>45", bad), ("rule r led on temp>4x off temp<2", bad),
        ("rule r led on hum>45 off hum<42", "error: unknown input. Available: "),
        ("rule r led blink", "ok: function r is running every 500 ms: led toggles"),
        ("rule r led blink 200", "ok: function r is running every 200 ms: led toggles"),
        ("rule r led blink fast", "error: MS must"), ("func rm r", "ok: r removed"), ("func rm r", "error: no function"),
    ]
    for i in range(0, len(cases), 5):
        part = cases[i:i + 5]
        out, req = b.say("試試", [reply("\n".join("$ " + c for c, _ in part)), reply("好")])
        r = [o.split("\n", 1)[1] for o in outputs(req[1])]
        for (c, e), x in zip(part, r, strict=True):
            assert x.startswith(e), (c, e, x)
    assert "temp: 25 C" in b.say("$ status")[0] and "no such command" in b.say("$ ls")[0]
    yield "all commands"

    # Without the manual, nothing is loaded and nobody is asked
    b.say("/clear")
    out, req = b.say("計數", [reply(f"$ func load <<END\n{FUNC}\nEND\n$ func load <<END\nmov r1\nEND"), reply("好")])
    assert len(outputs(req[1])) == 1
    assert "Not loaded yet" in outputs(req[1])[0] and ".func hot5" in outputs(req[1])[0], req[1]
    assert "hot5" not in out and "沒有操作板子" in out, out
    b.say("/clear")
    out, req = b.say("說明", [reply("$ help asm"), reply("好")])
    assert "ASSEMBLY MANUAL" in outputs(req[1])[0] and ".func hot5" in outputs(req[1])[0], req[1]
    ok = "ok: function count is running every 10 ms"
    for text in (f"$ func load <<END\n{FUNC}\nEND", f"```sh\n$ func load <<'EOF'\n{FUNC}\n  EOF\n```",
                 f"$ func load <<END\n{FUNC}\n```\n載入了", f"$ func load <<END\n{FUNC}",
                 f"寫好了\n```\n{FUNC}\n```\n要載入嗎？"):
        out, req = b.say("計數", [reply(text), reply("好")], ["y"])
        assert req[1]["messages"][-1]["content"].endswith(ok), (text, req[1]["messages"][-1])
    out, req = b.say("計數", [reply(f"$ func rm count\n$ func load <<END\n{FUNC}\nEND\n$ func rm count"), reply("好")], ["y"])
    assert [o.split("\n")[1][:9] for o in outputs(req[1])] == ["ok: count", "ok: funct", "ok: count"], req[1]
    out, req = b.say("計數", [reply("$ func load <<END\n" + FUNC.replace("ctx.s0", "ctx.x") + "\nEND"),
                            reply("$ func load <<END\nEND"), reply("$ func load"),
                            reply(f"$ func load <<END\n{FUNC}\nEND\n$ pin led on")], ["n"])
    assert 'line 3 "lw t0, ctx.x": NAME' in outputs(req[1])[0], req[1]
    assert "error: no program" in outputs(req[2])[0] and "error: no program" in outputs(req[3])[0]
    assert "已取消。想怎麼改？" in out and "no functions" in b.say("/status")[0], out
    yield "func load"

    out, _ = b.say("重複", [reply("$ ls")] * 3)
    assert "一直重複" in out, out
    out, _ = b.say("一直試", [reply("$ status")] * 10)
    assert "已嘗試 10 次" in out, out
    yield "limits"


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
    print("SHELL TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
