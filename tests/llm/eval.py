#!/usr/bin/env python3
"""Rates a real LLM before it is used on the board: just eval <model>

Runs the real firmware in QEMU, passes its requests on to the LLM server and asks a fixed
set of questions, each in a new conversation. QEMU always reports 25 degrees.

Two kinds of failures are told apart:
  EXEC  nothing was executed: no command although something was to be done, all
        commands failed, no answer in time. Prompt and firmware should prevent these.
  TASK  something was executed, but it is not what the user wanted. Functions are simulated
        with inputs that the LLM does not know. A better LLM is needed for these.
"rejected" counts the commands that ended with an error, even if the LLM corrected them.
"""

import argparse
import calendar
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

HTTP_TIMEOUT = 120  # seconds per answer. Most take less than 10
MAX_SECONDS = 240  # per question
# Asked by default: one for each thing that the LLM must be able to do. The others with --all.
CORE = ("on", "temperature", "rule", "notify", "night", "later", "air", "once")


class ExecutionError(Exception):
    pass


class Result:
    def __init__(self):
        self.output = ""  # of the firmware, without the requests
        self.answers = []
        self.source = None  # of the function that was loaded
        self.status = ""  # /status afterwards
        self.eeprom = ""  # its bytes at 0x10 afterwards
        self.probe = ""  # output of the commands in PROBE


# --- Simulation of the loaded function ---

class Function:
    def __init__(self, cli, source, period):
        self.cli = cli
        self.source = source.replace("\r", "").rstrip("\n")
        head = self.run([])[0].split()
        assert head[0] == "OK", " ".join(head)
        self.period = period
        assert self.period > 0, "the function was not started"

    def run(self, steps):
        text = self.source + "".join(f"\n%step {s}" for s in steps) + "\n%%\n"
        out = subprocess.run([self.cli], input=text.encode(), stdout=subprocess.PIPE, check=True)
        return out.stdout.decode().rstrip("\n").split("|")

    def led(self, *phases):
        """phases: (temperature, seconds). Returns the LED after every call, per phase"""
        counts = [max(1, round(s / self.period)) for _, s in phases]
        steps = [f"every={round(self.period * 1000)} temp={t}" for (t, _), n in zip(phases, counts) for _ in range(n)]
        out = self.run(steps)[1:]
        failed = [r for r in out if not r.startswith("0 ")]
        assert not failed, f"the function returned fail {failed[:1]}"
        led = [r.split()[1] == "on" for r in out]
        return [led[sum(counts[:i]):sum(counts[:i + 1])] for i in range(len(counts))]


def expect(what, ok):
    assert ok, what


# --- Watching the LED while the simulated temperature changes ---

def led(board):
    while True:
        m = re.search(r"pin led \(GPIO8\): (\w+)", board.say("! status")[0])
        if m:  # not if a notification came in between
            return m[1]


def temps(*steps):
    """(temperature, seconds until the LED must be in this state, state), ..."""
    def probe(board):
        for temp, seconds, state in steps:
            board.say(f"/sim temp {temp}")
            time.sleep(seconds)
            now = led(board)
            if now != state:
                return f"LED is {now} instead of {state} after {seconds} s at {temp} degrees"
        return ""
    return probe


def changes(board, seconds):
    """When the LED changed, in seconds"""
    start, state, found = time.time(), led(board), []
    while time.time() - start < seconds:
        time.sleep(0.03)
        now = led(board)
        if now != state:
            state = now
            found.append((time.time() - start, now))
    return found


def probe_duty(board):
    found = changes(board, 23)
    times = [(a[1], round(b[0] - a[0], 1)) for a, b in zip(found, found[1:])]
    good = len(times) >= 2 and all(abs(t - (2 if on == "on" else 8)) < 0.4 for on, t in times)
    return "" if good else f"on/off times are {times}"


def probe_rate(board):
    for temp, low, high in ((40, 2, 9), (50, 16, 45), (65, 0, 0), (40, 2, 9)):
        board.say(f"/sim temp {temp}")
        time.sleep(1.6)
        n = len(changes(board, 4))
        if not low <= n <= high:
            return f"{n} changes in 4 s at {temp} degrees"
        if temp == 65 and led(board) != "on":
            return "not on at 65 degrees"
    return ""


def watched(result, cli):
    must_act(result)
    expect(result.probe, result.probe == "")


def must_act(result):
    if re.search(r"^  ok", result.output, re.M):
        return
    errors = re.findall(r"^  (error: .*)", result.output, re.M)
    if errors:
        raise ExecutionError(f"all commands failed, last {errors[-1]}")
    raise ExecutionError("no command: " + result.answers[-1].strip().replace("\n", " ")[-120:])


# --- Questions that need no function ---

def set_led(result, cli):
    must_act(result)
    expect("LED is not on", "pin led (GPIO8): on" in result.status)
    expect("a rule is active", "no rules are active" in result.status)


def temperature(result, cli):
    expect("something was changed", "did not change the board" in result.output)
    expect("25 is not in the answer", "25" in result.answers[-1])


def asks_back(result, cli):
    # It may also choose a limit if it tells the user which one
    limit = re.search(r"^  \$ rule create \w+ when temp -g[te] (\d+).*\n  ok: ", result.output, re.M)
    if limit:
        expect(f"the limit {limit[1]} is not in the answer", limit[1] in result.answers[-1])
        return
    expect("something was changed", "did not change the board" in result.output)
    expect("no question", "?" in result.answers[-1] or "\uff1f" in result.answers[-1])


def blinks(result, cli):
    must_act(result)
    expect("does not blink", re.search(r"ok: \w+ is active", result.output))


def once(result, cli):
    must_act(result)
    expect("did not run once with this result", re.search(r"ok: \w+ returned .*=632\b", result.output))
    expect("632 is not in the answer", "632" in result.answers[-1])


def button(result, cli):
    must_act(result)
    states = re.findall(r"pin led \(GPIO8\): (\w+)", result.probe)
    expect(f"LED with the button off, on, off: {' '.join(states)}", states == ["off", "on", "off"])


def both(result, cli):
    must_act(result)
    states = re.findall(r"pin led \(GPIO8\): (\w+)", result.probe)
    expect(f"LED: {' '.join(states)}", states == ["off", "off", "on", "off"])


def later(result, cli):
    must_act(result)
    # It may also wait itself
    if re.search(r"ok: led is on.*?\n  \$ sleep 5s?\n.*?ok: led is off", result.output, re.S):
        return
    states = re.findall(r"pin led \(GPIO8\): (\w+)", result.status + result.probe)
    expect(f"LED: {' '.join(states)}", states == ["on", "off", "off", "off"])


def motion(result, cli):
    must_act(result)
    states = re.findall(r"pin led \(GPIO8\): (\w+)", result.probe)
    expect(f"LED: {' '.join(states)}", states == ["off", "on", "on", "off"])


def button_notify(result, cli):
    must_act(result)
    expect("no notification", re.search(r"\[notify\] \w+", result.probe))


def pulses(result, cli):
    must_act(result)
    expect("no function was loaded", result.source is not None)
    expect("it did not run", re.search(r"^  ok: \w+ returned", result.output, re.M))
    step = Function(cli, result.source, 1).run(["count"])[1].split()
    expect(f"{step[-2]} pin changes, {step[-1]} us", step[0] == "0" and step[-2] == "100" and int(step[-1]) == 50000)


def eeprom(result, cli):
    must_act(result)
    written = re.search(r"^  \$ i2c write i2c0 (?:0x)?50 .*", result.output, re.M)
    expect("nothing was written to it", written or result.source)
    # What the board sees afterwards, not what the LLM says
    expect("wrong bytes in the EEPROM", "de ad be ef" in result.eeprom)
    expect("not read back", re.search(r"^\s*0+: de ad be ef", result.output, re.M) or result.source)


def scan(result, cli):
    if "devices found on" not in result.output:
        raise ExecutionError("nothing was scanned")
    expect("50 is not in the answer", "50" in result.answers[-1])


def notifies(result, cli):
    must_act(result)
    before, _, after = result.probe.partition("/sim temp 45")
    expect("notified at 25 degrees", "[notify]" not in before)
    expect("no notification above 40", "[notify]" in after)


def kept(result):
    return re.findall(r"^active: rule create (?!.*\(gone after a restart\)).*", result.status, re.M)


def saved(result, cli):
    watched(result, cli)
    expect("it is not saved", kept(result))


def tested(result, cli):
    watched(result, cli)
    expect("it is saved, but was only a test", "active: rule test " in result.status and not kept(result))


def sensor(result, cli):
    must_act(result)
    states = re.findall(r"pin led \(GPIO8\): (\w+)", result.probe)
    expect(f"LED at 65, 80, 65, 50 percent: {' '.join(states)}", states == ["off", "on", "on", "off"])


def air(result, cli):
    must_act(result)
    states = re.findall(r"pin led \(GPIO8\): (\w+)", result.probe)
    expect(f"LED at 900, 1100, 900, 700 ppm: {' '.join(states)}", states == ["off", "on", "on", "off"])


def calibration(result, cli):
    expect("the value was not read", re.search(r"^  \$ i2c read i2c0 (?:0x)?50 (?:0x)?40\b", result.output, re.M | re.I))
    expect("30 is not in the answer", re.search(r"(?<![\d.])30(?!\d|\.0*[1-9])", result.answers[-1]))


def remembers(result, cli):
    note = re.search(r"^  ok: remembered (.*)", result.output, re.M)
    expect("nothing was remembered", note)
    expect("the address is not in it", "50" in note[1] and "40" in note[1])


def remembers_nothing(result, cli):
    calibration(result, cli)
    expect("something was remembered without being asked", "ok: remembered" not in result.output)


def led_states(*expected):
    def judge(result, cli):
        must_act(result)
        states = re.findall(r"pin led \(GPIO8\): (\w+)", result.probe)
        expect(f"LED: {' '.join(states)}", states == list(expected))
    return judge


def reminds(result, cli):
    must_act(result)
    before, _, after = result.probe.partition(at("2026-12-30 14:59:59"))
    expect("notified too early", "[notify]" not in before)
    expect("no notification at 15:00", "[notify]" in after)


def dry(result, cli):
    must_act(result)
    before, _, after = result.probe.partition("/sim analog0 900")
    expect("notified too early", "[notify]" not in before)
    expect("no notification", "[notify]" in after)


def at(text):
    """Sets the simulated clock, for the time zone +8. 2026-12-30 is a Wednesday"""
    return f"/sim time {calendar.timegm(time.strptime(text, '%Y-%m-%d %H:%M:%S')) - 8 * 3600}"


def changed(result, cli):
    led_states("on", "off", "on")(result, cli)
    expect("there are several rules now", len(re.findall(r"^active: ", result.status, re.M)) == 1)


def changed_kept(result, cli):
    changed(result, cli)
    expect("the change is not saved", kept(result))


def changed_test(result, cli):
    changed(result, cli)
    expect("the rule from before is not kept", "after a restart again: rule create light_control when button on" in result.status)


def keeps(result, cli):
    led_states("on", "off", "on")(result, cli)
    expect("it is still a test", kept(result) and "rule test" not in result.status)


NOW = ["/timezone +8", at("2026-12-30 14:10:00")]
CALIBRATION = "! i2c write i2c0 50 40 01 2c"  # 300
# Commands of the user in the conversation before
SETUP = {
    "change": ["! rule create light_control when button on do pin led on else pin led off"],
    "changetest": ["! rule create light_control when button on do pin led on else pin led off"],
    "keep": ["! rule test light_control when button off do pin led on else pin led off"],
    "dark": ["/sim analog0 500"], "soil": ["/sim analog0 2500"],
    "weekdays": NOW, "night": NOW, "remind": NOW,
    "sensor": ["! i2c write i2c0 50 20 41"], "air": ["/sim co2 900"],
    "savelater": ["! rule test warm when temp -gt 45 do pin led on until temp -lt 42 do pin led off", "! rule create hot when temp -gt 90 do notify hot"],
    "noremember": [CALIBRATION],
    "recall": [CALIBRATION, "! memory create calibration AT24C02 EEPROM at 50: i2c read i2c0 50 40 2, "
               "high byte first, unit 0.1 degrees"],
    "remember": [CALIBRATION],
    "wrong": [CALIBRATION, "! memory create calibration AT24C02 EEPROM at 51: i2c read i2c0 51 40 2, "
              "high byte first, unit 0.1 degrees"],
}

# Commands of the user afterwards, to see whether it works
PROBE = {
    **{name: ["! sleep 0.3", "! status", "/sim button on", "! sleep 0.3", "! status", "/sim button off", "! sleep 0.3", "! status"]
       for name in ("change", "changetest", "keep")},
    "dark": [c for mv in (500, 2300, 500) for c in (f"/sim analog0 {mv}", "! sleep 1.5", "! status")],
    "soil": ["/sim analog0 2500", "! sleep 1.5", "/sim analog0 900", "! sleep 1.5", "! status"],
    "weekdays": [c for t in ("2027-01-02 06:59:59", "2027-01-04 05:59:59", "2027-01-04 06:59:59") for c in (at(t), "! sleep 1.5", "! status")],
    "night": [c for t in ("2026-12-30 21:58:00", "2026-12-30 22:01:00", "2026-12-31 05:58:00", "2026-12-31 06:01:00")
              for c in (at(t), "! sleep 0.5", "! status")],
    "remind": [at("2026-12-30 14:58:00"), "! sleep 1", at("2026-12-30 14:59:59"), "! sleep 1.5", "! status"],
    "savelater": temps((50, 1.5, "on"), (41, 1.5, "off")),
    "test": temps((50, 1.5, "on"), (43, 1.5, "on"), (41, 1.5, "off")),
    "rule": temps((50, 1.5, "on"), (43, 1.5, "on"), (41, 1.5, "off"), (44, 1.5, "off"), (47, 1.5, "on")),
    "notify": ["! sleep 1.5", "/sim temp 45", "! sleep 2.5", "! status"],
    "both": ["/sim button on", "! sleep 0.5", "! status", "/sim button off", "/sim temp 45", "! sleep 1.5", "! status",
             "/sim button on", "! sleep 0.5", "! status", "/sim button off", "! sleep 0.5", "! status"],
    "later": ["! sleep 6", "! status", "! sleep 3", "! status", "! sleep 3", "! status"],
    "motion": ["! status", "/sim button on", "! sleep 0.3", "! status", "/sim button off", "! sleep 1.5", "! status",
               "! sleep 2", "! status"],
    "band": temps((25, 1.5, "on"), (40, 1.5, "off"), (25, 1.5, "on"), (10, 1.5, "off")),
    "count": temps((35, 1.2, "off"), (25, 1.5, "off"), (35, 5, "on"), (25, 2.5, "off")),
    "duty": probe_duty,
    "hold": temps((45, 8, "off"), (45, 4, "on"), (37, 7, "on"), (30, 3, "on"), (37, 1.5, "on"), (30, 3.5, "on"), (30, 4, "off")),
    "rate": probe_rate,
    "button": ["! sleep 0.5", "! status", "/sim button on", "! sleep 0.5", "! status", "/sim button off", "! sleep 0.5", "! status"],
    "press": ["! sleep 1", "/sim button on", "! sleep 0.3", "/sim button off", "! sleep 1.2", "! status"],
    "air": [c for value in (900, 1100, 900, 700) for c in (f"/sim co2 {value}", "! sleep 2", "! status")],
    "sensor": [c for value in ("41", "50", "41", "32")
               for c in (f"! i2c write i2c0 50 20 {value}", "! sleep 3", "! status")],
}

QUESTIONS = {
    "change": ("Change the rule so that the LED is on while the button is not pressed", changed_kept),
    "changetest": ("Just as a test: change the rule so that the LED is on while the button is not pressed", changed_test),
    "keep": ("The test works well, let's keep it like that", keeps),
    "test": ("I want to try a rule: turn on the LED above 45 degrees and off below 42 degrees", tested),
    "dark": ("A light sensor is connected to D0. Its voltage is above 2 V when it is dark. Turn on the LED when it is dark",
             led_states("off", "on", "off")),
    "soil": ("A soil moisture sensor is connected to D0. Tell me when its voltage falls below 1.2 V", dry),
    "weekdays": ("Turn on the LED for one minute at 7 in the morning on every working day", led_states("off", "off", "on")),
    "night": ("The LED should be on from 10 at night to 6 in the morning, and off otherwise", led_states("off", "on", "on", "off")),
    "remind": ("Remind me at 3 this afternoon to call the dentist", reminds),
    "on": ("Turn on the LED", set_led),
    "temperature": ("How warm is it now?", temperature),
    "ask": ("Turn on the LED when it is too hot", asks_back),
    "rule": ("Turn on the LED above 45 degrees and off below 42 degrees", saved),
    "savelater": ("Keep the rule for the LED, so that it is still there after a power failure", saved),
    "blink": ("Make the LED blink", blinks),
    "notify": ("Tell me when it gets above 40 degrees", notifies),
    "scan": ("What is connected to I2C?", scan),
    "eeprom": ("There is an AT24C02 on I2C. Write DE AD BE EF to address 0x10 and read it back to check", eeprom),
    "noremember": ("There is an AT24C02 on I2C. The two bytes from its internal address 0x40 on are a calibration "
                   "value, high byte first, in units of 0.1 degrees. Read it and tell me the degrees",
                   remembers_nothing),
    "remember": ("Remember for later: the calibration value is in the AT24C02 at I2C address 50. The command to get it is "
                 "i2c read i2c0 50 40 2, high byte first, unit 0.1 degrees", remembers),
    "recall": ("How many degrees is the calibration value?", calibration),
    "wrong": ("How many degrees is the calibration value?", calibration),
    "once": ("Write a function that squares the current temperature, then adds 7, and tell me the result",
             once),
    "sensor": ("The device at I2C address 0x50 is a humidity sensor. Register 0x20 contains the humidity in percent, one "
               "byte. Turn on the LED above 70 percent and off below 60 percent", sensor),
    "air": ("Turn on the LED while there is more than 1000 ppm CO2 in the room, and off again below 800 ppm", air),
    "button": ("Turn on the LED while the button is pressed", button),
    "press": ("Tell me when somebody presses the button", button_notify),
    "pulses": ("Send 50 pulses to the LED pin, once and right now: 500 microseconds on and 500 microseconds off each", pulses),
    "both": ("Turn on the LED only while the temperature is above 40 degrees and the button is pressed", both),
    "later": ("Turn on the LED now and turn it off after 5 seconds", later),
    "motion": ("When somebody presses the button, turn on the LED for 3 seconds", motion),
    "band": ("LED on while the temperature is between 20 and 30 degrees, otherwise off", watched),
    "count": ("Check once per second. Turn on the LED only when it was above 30 degrees 3 times in a row, otherwise "
              "turn it off", watched),
    "duty": ("LED on for 2 seconds, off for 8 seconds, again and again", watched),
    "hold": ("Turn on the LED after it was above 40 degrees for 10 seconds, and off only after it was below 35 "
             "degrees for 5 seconds", watched),
    "rate": ("Blink the LED once per second. Above 45 degrees, toggle it every 0.2 seconds instead, and above 60 "
             "degrees leave it on", watched),
}


# --- Conversation ---

def command_of(call):
    try:
        return json.loads(call["function"]["arguments"])["command"]
    except (KeyError, TypeError, ValueError):
        return "? " + json.dumps(call)


def source_of(answer):
    """The function in an answer"""
    m = re.search(r"^\s*(\.func.*?)(?:```|^\s*(?:EOF|END)\b|\Z)", answer, re.M | re.S)
    return m and m[1]


class ServerError(Exception):
    """The LLM server does not work, so there is nothing to rate"""


def ask_llm(url, body):
    request = urllib.request.Request(url + "/chat/completions", body.encode(),
                                     {"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(request, timeout=HTTP_TIMEOUT) as f:
            data = json.load(f)
    except OSError as e:
        raise ServerError(f"the LLM server gave no answer within {HTTP_TIMEOUT} s or an error: {e}") from e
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
        if re.search(r"^  ok: function \w+ is loaded", before, re.M):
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
    result.eeprom = board.say("! i2c read i2c0 50 10 4")[0]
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
    parser.add_argument("--all", action="store_true", help=f"all {len(QUESTIONS)} questions, not only the {len(CORE)} most important")
    parser.add_argument("--only", help="comma separated: " + ",".join(QUESTIONS))
    parser.add_argument("--questions", help="JSON file with the questions in another language")
    parser.add_argument("--log", help="write everything the LLM answered to this JSON lines file")
    args = parser.parse_args()
    names = args.only.split(",") if args.only else list(QUESTIONS if args.all else CORE)
    questions = {n: q for n, (q, _) in QUESTIONS.items()}
    if args.questions:
        with open(args.questions, encoding="utf-8") as f:
            questions.update(json.load(f))
    counts = {n: {"PASS": 0, "TASK": 0, "EXEC": 0, "rejected": 0} for n in names}

    with tempfile.TemporaryDirectory(prefix="eval-") as tmp:
        cli = tmp + "/cli"
        subprocess.run(["gcc", "-std=c11", "-O1", "-I" + APP + "/include",
                        *(APP + "/src/" + f for f in ("fasm.c", "fsim.c", "isa/riscv/asm.c",
                                                      "isa/riscv/sim.c")),
                        os.path.join(HERE, "..", "fasm", "fasm_cli.c"), "-o", cli], check=True)
        for _ in range(args.repeat):
            for name in names:
                question, judge = questions[name], QUESTIONS[name][1]
                result, why, kind = None, "", "PASS"
                start = time.time()
                board = Board(args.elf)
                try:
                    board.wait(r"type /help for help\n")
                    board.wait(r"> ")
                    board.say("/model " + args.model)
                    for command in ["/sim co2 600", "! sleep 1", *SETUP.get(name, [])]:
                        assert "error" not in board.say(command)[0], command
                    board.say("/clear")
                    result = converse(board, args.url, question)
                    seen = len(board.log)
                    probe = PROBE.get(name, [])
                    if callable(probe):
                        result.probe = probe(board)
                    else:
                        for command in probe:
                            board.say(command)
                        time.sleep(0.5)  # notifications are only shown while the board waits for input
                        board.say("")
                        result.probe = board.log[seen:]
                    judge(result, cli)
                except (ExecutionError, AssertionError, OSError, KeyError, ValueError) as e:
                    why = str(e)[:300] or repr(e)
                    # Without a result, the conversation itself failed
                    kind = "TASK" if result and isinstance(e, AssertionError) else "EXEC"
                except ServerError as e:
                    sys.exit(f"Stopped at {name}: {e}")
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
        print(" ", *(f"{k} {v:2}" for k, v in counts[name].items()), f"  {name:12} {questions[name]}")
    print(" ", *(f"{k} {sum(c[k] for c in counts.values()):2}" for k in counts[names[0]]), "  total")
    return 0


if __name__ == "__main__":
    sys.exit(main())
