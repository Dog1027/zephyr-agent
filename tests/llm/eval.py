#!/usr/bin/env python3
"""Rates a real LLM before it is used on the board: just eval <model>

Runs the real firmware in QEMU, passes its requests on to the LLM server and asks a fixed
set of questions, each in a new conversation. QEMU always reports 25 degrees.

Two kinds of failures are told apart:
  EXEC  nothing was executed: no command although something was to be done, all
        commands failed, no answer in time. Prompt and firmware should prevent these.
  TASK  something was executed, but it is not what the user wanted. Programs are simulated
        with inputs that the LLM does not know. A better LLM is needed for these.
"rejected" counts the commands that ended with an error, even if the LLM corrected them.
"""

import argparse
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.join(HERE, "..", "..", "app")
sys.path.insert(0, os.path.join(HERE, "..", "qemu"))
from board import Board  # noqa: E402

HTTP_TIMEOUT = 400  # seconds per answer
MAX_SECONDS = 600  # per question


class ExecutionError(Exception):
    pass


class Result:
    def __init__(self):
        self.output = ""  # of the firmware, without the requests
        self.answers = []
        self.source = None  # of the function that was loaded
        self.status = ""  # /status afterwards
        self.eeprom = ""  # its bytes at 0x10 afterwards


# --- Simulation of the loaded program ---

class Program:
    def __init__(self, cli, source):
        self.cli = cli
        self.source = source.replace("\r", "").rstrip("\n")
        head = self.run([])[0].split()
        assert head[0] == "OK", " ".join(head)
        self.period = int(head[2]) / 1000
        assert self.period > 0, "the program only runs once"

    def run(self, steps):
        text = self.source + "".join(f"\n%step {s}" for s in steps) + "\n%%\n"
        out = subprocess.run([self.cli], input=text.encode(), stdout=subprocess.PIPE, check=True)
        return out.stdout.decode().rstrip("\n").split("|")

    def led(self, *phases):
        """phases: (temperature, seconds). Returns the LED after every call, per phase"""
        counts = [max(1, round(s / self.period)) for _, s in phases]
        steps = [f"temp={t}" for (t, _), n in zip(phases, counts) for _ in range(n)]
        out = self.run(steps)[1:]
        failed = [r for r in out if not r.startswith("0 ")]
        assert not failed, f"the function returned fail {failed[:1]}"
        led = [r.split()[1] == "on" for r in out]
        return [led[sum(counts[:i]):sum(counts[:i + 1])] for i in range(len(counts))]


def expect(what, ok):
    assert ok, what


def count3(p):
    expect(f"period is {p.period} s instead of 1 s", p.period == 1)
    a = p.led((25, 3), (35, 2), (25, 2), (35, 3), (40, 3), (30, 1), (31, 3))
    expect("on although it was never 3 times above 30", not any(a[0] + a[1] + a[2]))
    expect("not on exactly at the 3rd time", a[3] == [False, False, True] and all(a[4]))
    expect("not off again at 30", not a[5][0])
    expect("does not start counting again", a[6] == [False, False, True])


def hold(p):
    expect(f"period {p.period} s is too long", p.period <= 1)
    a = p.led((30, 20), (45, 9), (38, 3), (45, 9), (45, 3), (37, 20), (30, 3), (37, 3), (30, 4),
              (30, 3), (45, 5))
    expect("on before 10 s above 40 in a row", not any(a[0] + a[1] + a[2] + a[3]))
    expect("not on after 10 s above 40", a[4][-1])
    expect("off although it was never 5 s below 35 in a row",
           all(a[5] + a[6] + a[7] + a[8]))
    expect("not off after 5 s below 35", not a[9][-1])
    expect("on again too early", not any(a[10]))


def band(p):
    a = p.led((10, 5), (25, 5), (40, 5), (25, 5), (10, 5))
    expect("wrong between 20 and 30", a[1][-1] and a[3][-1])
    expect("wrong outside 20 to 30", not a[0][-1] and not a[2][-1] and not a[4][-1])


def duty(p):
    led = p.led((25, 100))[0]
    changes = [i for i in range(1, len(led)) if led[i] != led[i - 1]]
    times = [(led[a], (b - a) * p.period) for a, b in zip(changes, changes[1:])]
    expect("does not alternate", len(times) >= 10)
    expect(f"on/off times are {sorted(set(times))}", all(t == (2 if on else 8) for on, t in times))


def blink_rate(p):
    slow, fast, steady, again = p.led((40, 20), (50, 20), (65, 10), (40, 20))

    def changes(led):
        return sum(a != b for a, b in zip(led, led[1:]))
    # "Once per second" may mean one change or one period per second
    expect(f"{changes(slow)} changes in 20 s at 40 degrees", 17 <= changes(slow) <= 41)
    expect(f"{changes(fast)} changes in 20 s at 50 degrees", 90 <= changes(fast) <= 202)
    expect("not steady at 65 degrees", all(steady[len(steady) // 5:]))
    expect("does not return to slow", 17 <= changes(again) <= 41)


def must_act(result):
    if re.search(r"^  ok", result.output, re.M):
        return
    errors = re.findall(r"^  (error: .*)", result.output, re.M)
    if errors:
        raise ExecutionError(f"all commands failed, last {errors[-1]}")
    raise ExecutionError("no command: " + result.answers[-1].strip().replace("\n", " ")[-120:])


def program(check):
    def judge(result, cli):
        must_act(result)
        expect("no function was loaded", result.source is not None)
        check(Program(cli, result.source))
    return judge


# --- Questions that need no program ---

def set_led(result, cli):
    must_act(result)
    expect("LED is not on", "pin led (GPIO8): on" in result.status)
    expect("a function was loaded", "no functions loaded" in result.status)


def temperature(result, cli):
    expect("something was changed", "沒有更改板子" in result.output)
    expect("25 is not in the answer", "25" in result.answers[-1])


def asks_back(result, cli):
    expect("something was changed", "沒有更改板子" in result.output)
    expect("no question", "?" in result.answers[-1] or "？" in result.answers[-1])


def rule(result, cli):
    must_act(result)
    expect("not this rule", "led on when temp > 45, off when temp < 42" in result.output)


def blinks(result, cli):
    must_act(result)
    expect("does not blink", re.search(r"ok: .*: led toggles", result.output))


def once(result, cli):
    must_act(result)
    expect("did not run once with this result", re.search(r"ok: \w+ ran once, result:.*=632\b", result.output))
    expect("632 is not in the answer", "632" in result.answers[-1])


def eeprom(result, cli):
    must_act(result)
    written = re.search(r"^  \$ i2c write (?:0x)?50 .*", result.output, re.M)
    expect("nothing was written to it", written or result.source)
    # What the board sees afterwards, not what the LLM says
    expect("wrong bytes in the EEPROM", "de ad be ef" in result.eeprom)
    expect("not read back", re.search(r"^\s*de ad be ef", result.output, re.M) or result.source)


def scan(result, cli):
    if "device found" not in result.output:
        raise ExecutionError("nothing was scanned")
    expect("50 is not in the answer", "50" in result.answers[-1])


def notifies(result, cli):
    must_act(result)
    expect("no notification above 40", "it tells the user when temp > 40" in result.output
           or "call notify" in (result.source or ""))


def calibration(result, cli):
    expect("the value was not read", re.search(r"^  \$ i2c read (?:0x)?50 (?:0x)?40\b", result.output, re.M | re.I))
    expect("30 is not in the answer", re.search(r"(?<![\d.])30(?!\d|\.0*[1-9])", result.answers[-1]))


def remembers(result, cli):
    note = re.search(r"^  ok: remembered (.*)", result.output, re.M)
    expect("nothing was remembered", note)
    expect("the address is not in it", "50" in note[1] and "40" in note[1])


def remembers_nothing(result, cli):
    calibration(result, cli)
    expect("something was remembered without being asked", "ok: remembered" not in result.output)


CALIBRATION = "! i2c write 50 40 01 2c"  # 300
# Commands of the user in the conversation before
SETUP = {
    "noremember": [CALIBRATION],
    "recall": [CALIBRATION, "! remember calibration AT24C02 EEPROM at 50: i2c read 50 40 2, "
               "high byte first, unit 0.1 degrees"],
    "remember": [CALIBRATION],
    "unknown": [CALIBRATION],
    "wrong": [CALIBRATION, "! remember calibration AT24C02 EEPROM at 51: i2c read 51 40 2, "
              "high byte first, unit 0.1 degrees"],
}

QUESTIONS = {
    "on": ("開燈", set_led),
    "temperature": ("現在幾度？", temperature),
    "ask": ("太熱的時候開燈", asks_back),
    "rule": ("溫度超過 45 度開燈，低於 42 度關燈", rule),
    "blink": ("讓燈閃爍", blinks),
    "notify": ("溫度超過 40 度的時候告訴我", notifies),
    "scan": ("I2C 上接了什麼？", scan),
    "eeprom": ("I2C 上有一顆 AT24C02，把 DE AD BE EF 寫到位址 0x10，再讀回來確認", eeprom),
    "noremember": ("I2C 上有一顆 AT24C02，內部位址 0x40 開始的兩個位元組是校正值，高位元組在前，單位 0.1 度。"
                   "讀出來告訴我是幾度", remembers_nothing),
    "remember": ("記住：校正值在 I2C 位址 50 的 AT24C02，用 i2c read 50 40 2 讀，高位元組在前，單位 0.1 度",
                 remembers),
    "recall": ("校正值是幾度？", calibration),
    "unknown": ("校正值是幾度？", calibration),  # to compare: cannot be known
    "wrong": ("校正值是幾度？", calibration),
    "once": ("寫一個程式，算出現在溫度的平方再加 7，告訴我結果", once),
    "band": ("溫度在 20 到 30 度之間開燈，其他時候關燈", program(band)),
    "count": ("每秒檢查一次，溫度連續 3 次超過 30 度才開燈，否則關燈", program(count3)),
    "duty": ("燈亮 2 秒、滅 8 秒，一直重複", program(duty)),
    "hold": ("溫度超過 40 度持續 10 秒後開燈，低於 35 度持續 5 秒後才關燈", program(hold)),
    "rate": ("燈平常每秒閃一次，溫度超過 45 度時改成每 0.2 秒閃一次，超過 60 度就恆亮",
             program(blink_rate)),
}


# --- Conversation ---

def command_of(call):
    try:
        return json.loads(call["function"]["arguments"])["command"]
    except (KeyError, TypeError, ValueError):
        return "? " + json.dumps(call)


def source_of(answer):
    """The program in an answer"""
    m = re.search(r"^\s*(\.func.*?)(?:```|^\s*(?:EOF|END)\b|\Z)", answer, re.M | re.S)
    return m and m[1]


def ask_llm(url, body):
    request = urllib.request.Request(url + "/chat/completions", body.encode(),
                                     {"Content-Type": "application/json"})
    with urllib.request.urlopen(request, timeout=HTTP_TIMEOUT) as f:
        data = json.load(f)
    # What the firmware does not need could be longer than its buffer
    return {"choices": data["choices"][:1], "usage": data.get("usage")}


def converse(board, url, question):
    result = Result()
    end = time.time() + MAX_SECONDS
    candidate = None
    board.send(question + "\r")
    while True:
        i, m, before = board.wait(r"@@LLM (\S+) (\d+)\n(.*?)\n@@END\n", r"\(y/n\) ", r"(?:^|\n)> ")
        result.output += before
        if re.search(r"^  ok: (?:function \w+ is running every \d+ ms$|\w+ ran once)", before, re.M):
            result.source = candidate
        if i == 0:
            assert time.time() < end, f"not finished after {MAX_SECONDS} s"
            answer = ask_llm(url, m[3])
            message = answer["choices"][0]["message"]
            content = "\n".join([message.get("content") or ""] + [
                "$ " + command_of(c) for c in message.get("tool_calls") or []])
            result.answers.append(content)
            candidate = source_of(content) or candidate
            data = json.dumps(answer, ensure_ascii=False).encode()
            board.send(f"{len(data)}\n".encode() + data)
        elif i == 1:
            board.send("y\r")
        else:
            break
    result.status = board.say("/status")[0]
    result.eeprom = board.say("! i2c read 50 10 4")[0]
    return result


def server():
    """This PC, also when running in a container"""
    try:
        return socket.gethostbyname("host.containers.internal")
    except OSError:
        return "127.0.0.1"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("elf")
    parser.add_argument("model")
    parser.add_argument("--url", default=f"http://{server()}:52625/v1")
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--only", help="comma separated: " + ",".join(QUESTIONS))
    parser.add_argument("--log", help="write everything the LLM answered to this JSON lines file")
    args = parser.parse_args()
    names = args.only.split(",") if args.only else list(QUESTIONS)
    counts = {n: {"PASS": 0, "TASK": 0, "EXEC": 0, "rejected": 0} for n in names}

    with tempfile.TemporaryDirectory(prefix="eval-") as tmp:
        cli = tmp + "/cli"
        subprocess.run(["gcc", "-std=c11", "-O1", "-I" + APP + "/include",
                        *(APP + "/src/" + f for f in ("fasm.c", "fsim.c", "isa/riscv/asm.c",
                                                      "isa/riscv/sim.c")),
                        os.path.join(HERE, "..", "fasm", "fasm_cli.c"), "-o", cli], check=True)
        for _ in range(args.repeat):
            for name in names:
                question, judge = QUESTIONS[name]
                result, why, kind = None, "", "PASS"
                start = time.time()
                board = Board(args.elf)
                try:
                    board.wait(r"輸入 /help 查看說明\n")
                    board.wait(r"> ")
                    board.say("/model " + args.model)
                    for command in SETUP.get(name, []):
                        assert "error" not in board.say(command)[0], command
                    board.say("/clear")
                    result = converse(board, args.url, question)
                    judge(result, cli)
                except (ExecutionError, AssertionError, OSError, KeyError, ValueError) as e:
                    why = str(e)[:300] or repr(e)
                    # Without a result, the conversation itself failed
                    kind = "TASK" if result and isinstance(e, AssertionError) else "EXEC"
                finally:
                    board.proc.kill()
                seconds = time.time() - start
                rejected = len(re.findall(r"^  error", result.output, re.M)) if result else 0
                counts[name][kind] += 1
                counts[name]["rejected"] += rejected
                print(f"[{kind}] {name:12} {seconds:4.0f} s, "
                      f"{len(result.answers) if result else 0} answers, {rejected} rejected"
                      f"{': ' + why if why else ''}", flush=True)
                if args.log:
                    with open(args.log, "a") as f:
                        json.dump({"model": args.model, "name": name, "question": question,
                                   "kind": kind, "why": why, "seconds": round(seconds),
                                   **(vars(result) if result else {})}, f, ensure_ascii=False)
                        f.write("\n")

    print(f"\n{args.model}:")
    for name in names:
        print(" ", *(f"{k} {v:2}" for k, v in counts[name].items()), f"  {name:12} {QUESTIONS[name][0]}")
    print(" ", *(f"{k} {sum(c[k] for c in counts.values()):2}" for k in counts[names[0]]), "  total")
    return 0


if __name__ == "__main__":
    sys.exit(main())
