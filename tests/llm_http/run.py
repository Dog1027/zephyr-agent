#!/usr/bin/env python3
"""Fake server for the HTTP client test: run.py <zephyr.exe>"""

import json
import re
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

TEXT = json.dumps({"content": "\u56de\u7b54 " * 1500}, ensure_ascii=False).encode()
EXPECTED_BODY = ["\u4e2d\u6587 \"x\"\n"] * 3000 + [0]
errors = []


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, body, status=200):
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path != "/v1/models":
            errors.append(f"wrong path {self.path}")
        self.reply(TEXT)

    def do_POST(self):
        data = self.rfile.read(int(self.headers["Content-Length"]))
        if json.loads(data) != EXPECTED_BODY or self.headers["Content-Type"] != "application/json":
            errors.append(f"{self.path}: wrong request")
        kind = self.path.removeprefix("/v1/")
        if kind == "length":
            self.reply(TEXT)
        elif kind in ("chunked", "slow", "close"):
            self.send_response(200)
            if kind == "close":
                self.send_header("Connection", "close")
                self.close_connection = True
            else:
                self.send_header("Transfer-Encoding", "chunked")
            if kind == "slow":
                time.sleep(12)
            self.end_headers()
            for i in range(0, len(TEXT), 777):
                part = TEXT[i:i + 777]
                self.wfile.write(part if kind == "close" else b"%x\r\n%s\r\n" % (len(part), part))
            if kind != "close":
                self.wfile.write(b"0\r\n\r\n")
        elif kind == "error":
            self.reply(b'{"error":"model not found"}', 404)
        elif kind == "busy":
            self.reply(b"loading", 503)
        elif kind == "large":
            self.reply(b"x" * 20000)
        elif kind == "drop":
            self.close_connection = True


def main():
    server = ThreadingHTTPServer(("127.0.0.1", 18080), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    out = subprocess.run([sys.argv[1]], stdout=subprocess.PIPE, timeout=60).stdout.decode()

    checksum = 0
    for b in TEXT:
        checksum = (checksum * 31 + b) & 0xFFFFFFFF
    good = f"{len(TEXT)} {checksum}"
    results = dict(re.findall(r"RESULT \S+/(\w+) (.*)", out))
    failed = list(errors)
    for name in ("models", "length", "chunked", "slow", "close"):
        if results.get(name) != good:
            failed.append(f"{name}: {results.get(name)}, expected {good}")
    temporary = {name for name, r in results.items() if r == "-11"}  # LLM_E_TEMPORARY
    if temporary != {"busy", "drop", "refused"}:
        failed.append(f"wrong errors are temporary: {temporary}")
    for name, message in (("busy", "HTTP 503: loading"), ("error", "HTTP 404: {\"error\":\"model not found\"}"), ("large", "too long"),
                          ("drop", "Connection lost"), ("refused", "Cannot connect to 127.0.0.1:18081"),
                          ("tls", "Set the server first")):
        if not results.get(name, "").startswith("-") or message not in out:
            failed.append(f"{name}: {results.get(name)}")
    if failed:
        print(out)
    for f in failed:
        print(f"[FAIL] {f}")
    print("[FAIL] llm_http" if failed else "[PASS] llm_http: 11 requests")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
