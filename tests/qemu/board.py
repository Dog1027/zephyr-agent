"""The firmware in QEMU, for a test that plays the user and the LLM"""

import codecs
import json
import os
import re
import select
import subprocess
import time

from run import find_qemu

TIMEOUT = 20  # seconds per step
CANCEL = b"\x03"  # instead of an answer: Ctrl-C while waiting


def check_numbers(system):
    """The numbers in the system prompt follow each other, whatever the firmware has, and "see N" is one of them"""
    numbers, letters = re.findall(r"^(\d)\. ", system, re.M), re.findall(r"^   ([a-z])\) ", system, re.M)
    assert numbers == [str(i + 1) for i in range(len(numbers))] and len(numbers) >= 4, system
    assert letters == list("abcdefgh"[:len(letters)]) and len(letters) >= 2, system
    assert set(re.findall(r"see (\d)", system)) <= set(numbers), system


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

    def say(self, line, llm=()):
        """Sends a line and plays the LLM until the next prompt. Returns (output, requests)"""
        llm, out, requests = list(llm), "", []
        self.send((line if isinstance(line, bytes) else line.encode()) + b"\r")
        while True:
            i, m, before = self.wait(r"@@LLM (\S+) (\d+)\n(.*?)\n@@END\n", r"(?:^|\n)> ")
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
            else:
                assert not llm, f"not used: {llm}, output: {out}"
                return out, requests


def call(*commands, text=None, reason="tool_calls"):
    """An answer that calls the tool once per command"""
    calls = [{"index": i, "id": f"call_{i}", "type": "function", "function": {
        "name": "shell", "arguments": json.dumps({"command": c}, ensure_ascii=False)}} for i, c in enumerate(commands)]
    return json.dumps({"choices": [{"finish_reason": reason, "message": {
        "role": "assistant", "content": text, "tool_calls": calls}}]})


def reply(text, reason="stop"):
    return json.dumps({"choices": [{"finish_reason": reason, "message": {"role": "assistant", "content": text}}]})
