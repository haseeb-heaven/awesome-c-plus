#!/usr/bin/env python3
"""Minimal LSP client that drives a real clsp session over stdio.

Demonstrates the framework end to end: initialize handshake, didOpen with a
JSON syntax error, publishDiagnostics, an incremental didChange that fixes the
document, hover, completion and the shutdown/exit lifecycle.

Usage:  python3 apps/clsp/examples/lsp_client.py [path/to/clsp]
"""

import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BIN = Path(sys.argv[1]) if len(sys.argv) > 1 else HERE.parent / "bin" / "clsp"


class Client:
    def __init__(self, exe):
        self.proc = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL)

    def send(self, obj):
        body = json.dumps(obj).encode("utf-8")
        self.proc.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.proc.stdin.flush()
        print("--> " + json.dumps(obj, ensure_ascii=False))

    def read(self):
        header = b""
        while not header.endswith(b"\r\n\r\n"):
            header += self.proc.stdout.read(1)
        length = 0
        for line in header.decode().split("\r\n"):
            if line.lower().startswith("content-length:"):
                length = int(line.split(":", 1)[1])
        msg = json.loads(self.proc.stdout.read(length))
        print("<-- " + json.dumps(msg, ensure_ascii=False))
        return msg

    def request(self, rid, method, params=None):
        msg = {"jsonrpc": "2.0", "id": rid, "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)
        while True:
            resp = self.read()
            if resp.get("id") == rid and "method" not in resp:
                return resp

    def notify(self, method, params=None):
        msg = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)


def main():
    doc = (
        '{\n'
        '  "users": [\n'
        '    {"name": "ada", "age": 36},\n'
        '  ],\n'
        '  "count": 2\n'
        '}'
    )
    uri = "file:///demo.json"
    c = Client(BIN)
    c.request(1, "initialize", {"processId": None, "rootUri": None, "capabilities": {}})
    c.notify("initialized", {})
    c.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "json",
                                                      "version": 1, "text": doc}})
    broken = c.read()
    assert broken["params"]["diagnostics"][0]["message"] == "trailing comma in array"

    # Remove the trailing comma after the object on line 2 (character 30..31).
    c.notify("textDocument/didChange", {"textDocument": {"uri": uri, "version": 2},
                                        "contentChanges": [{"range": {"start": {"line": 2, "character": 30},
                                                                      "end": {"line": 2, "character": 31}},
                                                            "text": ""}]})
    fixed = c.read()
    assert fixed["params"]["diagnostics"] == []

    c.request(2, "textDocument/hover", {"textDocument": {"uri": uri},
                                        "position": {"line": 1, "character": 4}})
    c.request(3, "textDocument/completion", {"textDocument": {"uri": uri},
                                             "position": {"line": 4, "character": 2}})
    c.request(4, "shutdown")
    c.notify("exit")
    code = c.proc.wait(timeout=5)
    print(f"(exit code {code})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
