"""End-to-end tests for clsp — the C+ Language Server Protocol framework.

The suite drives the real release binary: CLI subcommands (--version, --help,
selftest, check), the stdio transport (Content-Length framing, malformed
frames), the JSON-RPC dispatcher and every LSP method clsp implements, for
both the JSON and the C+ sample analyzers.

Run with:  python3 -m pytest tests/clsp -q   (or python3 -m unittest discover)
"""

import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "clsp"
BIN = PROJECT / "bin" / "clsp"
BUILD_SH = PROJECT / "build.sh"

_built = False


def ensure_built():
    global _built
    if _built and BIN.exists():
        return
    if not BIN.exists():
        env = dict(os.environ)
        result = subprocess.run(
            ["bash", str(BUILD_SH), "--release"],
            cwd=str(PROJECT), capture_output=True, text=True, env=env,
        )
        if result.returncode != 0:
            raise RuntimeError(
                "clsp build failed:\n" + result.stdout[-2000:] + "\n" + result.stderr[-2000:]
            )
    _built = True


def setUpModule():
    ensure_built()


def utf16_col(text_before: str) -> int:
    """UTF-16 code units in a Python string (LSP default position encoding)."""
    return len(text_before.encode("utf-16-le")) // 2


class LspClient:
    """Minimal LSP client over stdio with Content-Length framing."""

    def __init__(self, args=()):
        self.proc = subprocess.Popen(
            [str(BIN), *args],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        self._q = queue.Queue()
        self.notifications = []
        self._next_id = 0
        self._stderr = None
        self._reader = threading.Thread(target=self._read_loop, daemon=True)
        self._reader.start()

    def _read_loop(self):
        out = self.proc.stdout
        try:
            while True:
                header = b""
                while not header.endswith(b"\r\n\r\n"):
                    c = out.read(1)
                    if not c:
                        self._q.put(None)
                        return
                    header += c
                length = None
                for line in header.decode("ascii").split("\r\n"):
                    if line.lower().startswith("content-length:"):
                        length = int(line.split(":", 1)[1].strip())
                if length is None:
                    self._q.put(ValueError(f"response without Content-Length: {header!r}"))
                    return
                body = out.read(length)
                self._q.put((header, json.loads(body.decode("utf-8"))))
        except Exception as exc:  # pragma: no cover - diagnostic path
            self._q.put(exc)

    def send_raw(self, data: bytes):
        self.proc.stdin.write(data)
        self.proc.stdin.flush()

    def send(self, obj):
        body = json.dumps(obj).encode("utf-8")
        self.send_raw(b"Content-Length: %d\r\n\r\n" % len(body) + body)

    def notify(self, method, params=None):
        msg = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)

    def request(self, method, params=None, req_id=None, timeout=10):
        if req_id is None:
            self._next_id += 1
            req_id = self._next_id
        msg = {"jsonrpc": "2.0", "id": req_id, "method": method}
        if params is not None:
            msg["params"] = params
        self.send(msg)
        deadline = time.time() + timeout
        while True:
            item = self.recv(timeout=deadline - time.time())
            if item.get("id") == req_id and "method" not in item:
                return item

    def recv(self, timeout=10):
        remaining = max(0.01, timeout)
        try:
            item = self._q.get(timeout=remaining)
        except queue.Empty:
            raise AssertionError("timed out waiting for a message from clsp")
        if item is None:
            raise AssertionError("clsp closed stdout unexpectedly")
        if isinstance(item, Exception):
            raise item
        _, obj = item
        return obj

    def recv_notification(self, method, timeout=10):
        for i, n in enumerate(self.notifications):
            if n.get("method") == method:
                return self.notifications.pop(i)
        deadline = time.time() + timeout
        while True:
            obj = self.recv(timeout=deadline - time.time())
            if obj.get("method") == method:
                return obj
            if "method" in obj:
                self.notifications.append(obj)

    def initialize(self, **capabilities):
        params = {"processId": None, "rootUri": None, "capabilities": capabilities}
        resp = self.request("initialize", params)
        self.notify("initialized", {})
        return resp

    def open(self, uri, text, language_id=None, version=1):
        doc = {"uri": uri, "version": version, "text": text}
        if language_id is not None:
            doc["languageId"] = language_id
        self.notify("textDocument/didOpen", {"textDocument": doc})
        return self.recv_notification("textDocument/publishDiagnostics")

    def change(self, uri, changes, version=2):
        self.notify(
            "textDocument/didChange",
            {"textDocument": {"uri": uri, "version": version}, "contentChanges": changes},
        )
        return self.recv_notification("textDocument/publishDiagnostics")

    def shutdown(self):
        resp = self.request("shutdown")
        self.notify("exit")
        return resp

    def wait(self, timeout=10):
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            raise AssertionError("clsp did not exit in time")

    def stderr_text(self):
        if self._stderr is None:
            try:
                self._stderr = self.proc.stderr.read().decode("utf-8", "replace")
            except Exception:
                self._stderr = ""
        return self._stderr

    def close(self):
        if self.proc.poll() is None:
            try:
                self.proc.stdin.close()
            except Exception:
                pass
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)


def new_client(testcase, args=(), init=True):
    c = LspClient(args)
    testcase.addCleanup(c.close)
    if init:
        resp = c.initialize()
        assert "result" in resp, resp
    return c


JSON_URI = "file:///workspace/data.json"
CP_URI = "file:///workspace/app.cp"

JSON_SAMPLE = (
    '{\n'
    '  "users": [\n'
    '    {"name": "ada", "age": 36},\n'
    '    {"name": "grace", "age": 45}\n'
    '  ],\n'
    '  "count": 2,\n'
    '  "nested": {"enabled": true, "ratio": 0.5, "note": null}\n'
    '}\n'
)

CP_SAMPLE = (
    '#define MAX_ITEMS 16\n'
    'typedef struct Point {\n'
    '    int x;\n'
    '    int y;\n'
    '} Point;\n'
    '\n'
    'class Buffer {\n'
    '    char *data;\n'
    '    size_t len;\n'
    '    Buffer() {\n'
    '        this->data = (char *)0;\n'
    '        this->len = 0;\n'
    '    }\n'
    '    void drop(void) {\n'
    '        free(this->data);\n'
    '    }\n'
    '    int push(const char *item) {\n'
    '        return (int)this->len;\n'
    '    }\n'
    '};\n'
    '\n'
    'enum Mode { MODE_FAST, MODE_SAFE = 2, MODE_DEBUG };\n'
    '\n'
    'static int helper(int value) {\n'
    '    return value + MAX_ITEMS;\n'
    '}\n'
    '\n'
    'static char g_scratch[64];\n'
)


# ---------------------------------------------------------------------------
# CLI: --version / --help / selftest / check
# ---------------------------------------------------------------------------

class CliTests(unittest.TestCase):
    def run_bin(self, *args, **kw):
        return subprocess.run([str(BIN), *args], capture_output=True, text=True, timeout=kw.get("timeout", 60))

    def test_version(self):
        r = self.run_bin("--version")
        self.assertEqual(r.returncode, 0)
        self.assertTrue(r.stdout.startswith("clsp 1.0.0"), r.stdout)
        self.assertIn("LSP 3.17", r.stdout)

    def test_help_lists_commands(self):
        r = self.run_bin("--help")
        self.assertEqual(r.returncode, 0)
        for word in ("serve", "check", "selftest", "--lang", "--log", "initialize", "textDocument/completion"):
            self.assertIn(word, r.stdout)

    def test_selftest_passes(self):
        r = self.run_bin("selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("clsp selftest:", r.stdout)
        self.assertIn("0 failed", r.stdout)
        passed = int(r.stdout.split("clsp selftest:")[1].split("passed")[0].strip())
        self.assertGreaterEqual(passed, 100)

    def test_selftest_verbose(self):
        r = self.run_bin("selftest", "--verbose")
        self.assertEqual(r.returncode, 0)
        self.assertIn("ok   protocol initialize result", r.stdout)
        self.assertIn("ok   transport rejects oversized message", r.stdout)

    def test_unknown_command(self):
        r = self.run_bin("frobnicate")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown command", r.stderr)

    def test_unknown_serve_option(self):
        r = self.run_bin("serve", "--bogus")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown serve option", r.stderr)

    def test_check_valid_json(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "ok.json"
            p.write_text(JSON_SAMPLE)
            r = self.run_bin("check", str(p))
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(r.stdout, "")

    def test_check_invalid_json_text_output(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "bad.json"
            p.write_text('{\n  "a": 1,\n}\n')
            r = self.run_bin("check", str(p))
            self.assertEqual(r.returncode, 1)
            line = r.stdout.strip().splitlines()[0]
            self.assertTrue(line.startswith(f"{p}:3:1: error[json-syntax]:"), line)
            self.assertIn("trailing comma", line)

    def test_check_json_format(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "bad.json"
            p.write_text('{"a": 1,}')
            r = self.run_bin("check", "--json", str(p))
            self.assertEqual(r.returncode, 1)
            data = json.loads(r.stdout)
            self.assertEqual(len(data), 1)
            self.assertEqual(data[0]["file"], str(p))
            self.assertEqual(data[0]["language"], "json")
            self.assertFalse(data[0]["ok"])
            diag = data[0]["diagnostics"][0]
            self.assertEqual(diag["line"], 0)
            self.assertEqual(diag["character"], 8)
            self.assertEqual(diag["severity"], 1)
            self.assertEqual(diag["code"], "json-syntax")
            self.assertIn("trailing comma", diag["message"])

    def test_check_duplicate_key_is_warning_not_error(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "dup.json"
            p.write_text('{"a": 1, "a": 2}')
            r = self.run_bin("check", "--json", str(p))
            self.assertEqual(r.returncode, 0, r.stdout)
            data = json.loads(r.stdout)[0]
            self.assertTrue(data["ok"])
            self.assertEqual(len(data["diagnostics"]), 1)
            self.assertEqual(data["diagnostics"][0]["severity"], 2)
            self.assertEqual(data["diagnostics"][0]["code"], "duplicate-key")

    def test_check_cplus_reports_bracket_errors(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "bad.cp"
            p.write_text("class Widget {\n    void run(void) {\n        int x = 1;\n    }\n")
            r = self.run_bin("check", str(p))
            self.assertEqual(r.returncode, 1)
            self.assertIn("error[cplus-bracket]", r.stdout)
            self.assertIn("unclosed '{'", r.stdout)
            self.assertIn(f"{p}:", r.stdout)

    def test_check_cplus_valid(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "ok.cp"
            p.write_text(CP_SAMPLE)
            r = self.run_bin("check", "--json", str(p))
            self.assertEqual(r.returncode, 0, r.stdout)
            data = json.loads(r.stdout)[0]
            self.assertEqual(data["language"], "cplus")
            self.assertTrue(data["ok"])
            self.assertEqual(data["diagnostics"], [])
            self.assertGreaterEqual(data["symbols"], 10)

    def test_check_language_detection_by_extension_and_override(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "code.json"
            p.write_text("int add(int a, int b) { return a + b; }\n")
            r = self.run_bin("check", "--json", str(p))
            self.assertEqual(r.returncode, 1)  # valid-looking text is not JSON
            self.assertEqual(json.loads(r.stdout)[0]["language"], "json")
            r2 = self.run_bin("check", "--json", "--lang", "cplus", str(p))
            self.assertEqual(r2.returncode, 0)
            self.assertEqual(json.loads(r2.stdout)[0]["language"], "cplus")

    def test_check_missing_file(self):
        r = self.run_bin("check", "/nonexistent/path/nope.json")
        self.assertEqual(r.returncode, 2)
        self.assertIn("cannot open", r.stderr)

    def test_check_no_files(self):
        r = self.run_bin("check")
        self.assertEqual(r.returncode, 2)
        self.assertIn("requires at least one FILE", r.stderr)

    def test_check_bad_lang_value(self):
        r = self.run_bin("check", "--lang", "ruby", "x.json")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown language", r.stderr)

    def test_check_utf16_column_for_emoji(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "emoji.json"
            text = '{"emote": "😀", "oops": }'
            p.write_text(text, encoding="utf-8")
            r = self.run_bin("check", "--json", str(p))
            self.assertEqual(r.returncode, 1)
            diag = json.loads(r.stdout)[0]["diagnostics"][0]
            expected = utf16_col(text[: text.index("}")])
            self.assertEqual(diag["line"], 0)
            self.assertEqual(diag["character"], expected)
            self.assertIn("unexpected character '}'", diag["message"])


# ---------------------------------------------------------------------------
# Transport: framing, malformed input, lifecycle, negative tests
# ---------------------------------------------------------------------------

class TransportTests(unittest.TestCase):
    def test_handshake_shutdown_exit_zero(self):
        c = new_client(self)
        resp = c.request("shutdown")
        self.assertIsNone(resp["result"])
        c.notify("exit")
        self.assertEqual(c.wait(), 0)

    def test_exit_without_shutdown_exits_one(self):
        c = new_client(self)
        c.notify("exit")
        self.assertEqual(c.wait(), 1)

    def test_eof_after_shutdown_exits_zero(self):
        c = new_client(self)
        c.request("shutdown")
        c.proc.stdin.close()
        self.assertEqual(c.wait(), 0)

    def test_eof_without_shutdown_exits_one(self):
        c = new_client(self)
        c.proc.stdin.close()
        self.assertEqual(c.wait(), 1)

    def test_content_type_and_lowercase_header_accepted(self):
        c = new_client(self)
        body = json.dumps({"jsonrpc": "2.0", "id": 41, "method": "shutdown"}).encode()
        frame = (
            b"content-type: application/vscode-jsonrpc; charset=utf-8\r\n"
            b"content-length: " + str(len(body)).encode() + b"\r\n"
            b"x-extra: ignored\r\n\r\n" + body
        )
        c.send_raw(frame)
        resp = c.recv()
        self.assertEqual(resp["id"], 41)
        self.assertIn("result", resp)

    def test_pipelined_requests_in_one_write(self):
        c = new_client(self)
        bodies = [
            json.dumps({"jsonrpc": "2.0", "id": 1, "method": "shutdown"}).encode(),
            json.dumps({"jsonrpc": "2.0", "id": 2, "method": "textDocument/documentSymbol",
                        "params": {"textDocument": {"uri": "file:///nope.json"}}}).encode(),
        ]
        frame = b"".join(b"Content-Length: %d\r\n\r\n" % len(b) + b for b in bodies)
        c.send_raw(frame)
        r1 = c.recv()
        r2 = c.recv()
        self.assertEqual(r1["id"], 1)
        self.assertIsNone(r1["result"])
        self.assertEqual(r2["id"], 2)
        self.assertEqual(r2["error"]["code"], -32600)  # after shutdown

    def test_byte_by_byte_framing(self):
        c = new_client(self)
        body = json.dumps({"jsonrpc": "2.0", "id": 7, "method": "shutdown"}).encode()
        frame = b"Content-Length: %d\r\n\r\n" % len(body) + body
        for i in range(len(frame)):
            c.send_raw(frame[i:i + 1])
            time.sleep(0.001)
        resp = c.recv()
        self.assertEqual(resp["id"], 7)
        self.assertIsNone(resp["result"])

    def test_malformed_json_returns_parse_error(self):
        c = new_client(self)
        body = b'{"jsonrpc": "2.0", '
        c.send_raw(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        resp = c.recv()
        self.assertIsNone(resp["id"])
        self.assertEqual(resp["error"]["code"], -32700)
        self.assertIn("Parse error", resp["error"]["message"])
        # the server stays alive after a parse error
        self.assertIsNone(c.request("shutdown")["result"])

    def test_empty_body_is_parse_error(self):
        c = new_client(self)
        c.send_raw(b"Content-Length: 0\r\n\r\n")
        resp = c.recv()
        self.assertEqual(resp["error"]["code"], -32700)

    def test_missing_content_length_is_fatal(self):
        c = new_client(self)
        c.send_raw(b'{"jsonrpc":"2.0","id":1,"method":"shutdown"}\r\n\r\n')
        self.assertEqual(c.wait(), 2)
        self.assertIn("transport error", c.stderr_text())
        self.assertIn("missing Content-Length", c.stderr_text())

    def test_invalid_content_length_is_fatal(self):
        c = new_client(self)
        c.send_raw(b"Content-Length: twelve\r\n\r\n{}")
        self.assertEqual(c.wait(), 2)
        self.assertIn("invalid Content-Length", c.stderr_text())

    def test_oversized_message_is_rejected(self):
        c = new_client(self, args=["--max-message", "200"])
        body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "shutdown", "params": {"pad": "x" * 300}}).encode()
        c.send_raw(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.assertEqual(c.wait(), 2)
        self.assertIn("too large", c.stderr_text())

    def test_truncated_body_is_fatal(self):
        c = new_client(self)
        c.send_raw(b"Content-Length: 100\r\n\r\n{\"jsonrpc\"")
        c.proc.stdin.close()
        self.assertEqual(c.wait(), 2)
        self.assertIn("unexpected end of input", c.stderr_text())

    def test_log_file_records_transcript(self):
        with tempfile.TemporaryDirectory() as td:
            log = Path(td) / "trace.log"
            c = new_client(self, args=["--log", str(log)])
            note = c.open(JSON_URI, '{"a": 1}')
            self.assertEqual(note["params"]["diagnostics"], [])
            c.request("shutdown")
            c.notify("exit")
            c.wait()
            text = log.read_text()
            self.assertIn(">>> ", text)
            self.assertIn("<<< ", text)
            self.assertIn("publishDiagnostics", text)
            self.assertIn('"method": "initialize"', text)


class LifecycleTests(unittest.TestCase):
    def test_request_before_initialize_is_rejected(self):
        c = new_client(self, init=False)
        resp = c.request("textDocument/documentSymbol", {"textDocument": {"uri": JSON_URI}})
        self.assertEqual(resp["error"]["code"], -32002)
        self.assertEqual(c.request("shutdown")["error"]["code"], -32002)

    def test_initialize_capabilities(self):
        c = LspClient()
        self.addCleanup(c.close)
        resp = c.initialize()
        result = resp["result"]
        caps = result["capabilities"]
        self.assertEqual(caps["positionEncoding"], "utf-16")
        self.assertTrue(caps["textDocumentSync"]["openClose"])
        self.assertEqual(caps["textDocumentSync"]["change"], 2)
        self.assertEqual(caps["textDocumentSync"]["save"], {"includeText": False})
        self.assertFalse(caps["completionProvider"]["resolveProvider"])
        self.assertIn(":", caps["completionProvider"]["triggerCharacters"])
        for key in ("hoverProvider", "definitionProvider", "referencesProvider",
                    "documentSymbolProvider", "workspaceSymbolProvider"):
            self.assertTrue(caps[key], key)
        self.assertEqual(result["serverInfo"], {"name": "clsp", "version": "1.0.0"})

    def test_double_initialize_rejected(self):
        c = new_client(self)
        resp = c.request("initialize", {"processId": None, "capabilities": {}})
        self.assertEqual(resp["error"]["code"], -32600)
        self.assertIn("already initialized", resp["error"]["message"])

    def test_request_after_shutdown_rejected(self):
        c = new_client(self)
        self.assertIsNone(c.request("shutdown")["result"])
        resp = c.request("textDocument/documentSymbol", {"textDocument": {"uri": JSON_URI}})
        self.assertEqual(resp["error"]["code"], -32600)
        self.assertEqual(resp["error"]["code"], -32600)

    def test_double_shutdown_rejected(self):
        c = new_client(self)
        self.assertIsNone(c.request("shutdown")["result"])
        resp = c.request("shutdown")
        self.assertEqual(resp["error"]["code"], -32600)

    def test_method_not_found(self):
        c = new_client(self)
        resp = c.request("textDocument/rename", {"textDocument": {"uri": JSON_URI}})
        self.assertEqual(resp["error"]["code"], -32601)
        self.assertEqual(resp["error"]["message"], "Method not found")

    def test_invalid_params_missing_text_document(self):
        c = new_client(self)
        resp = c.request("textDocument/hover", {"position": {"line": 0, "character": 0}})
        self.assertEqual(resp["error"]["code"], -32602)
        self.assertIn("textDocument.uri", resp["error"]["message"])

    def test_invalid_params_missing_position(self):
        c = new_client(self)
        c.open(JSON_URI, '{"a": 1}')
        resp = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI}})
        self.assertEqual(resp["error"]["code"], -32602)
        self.assertIn("position", resp["error"]["message"])

    def test_invalid_params_negative_position(self):
        c = new_client(self)
        c.open(JSON_URI, '{"a": 1}')
        resp = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                "position": {"line": -1, "character": 0}})
        self.assertEqual(resp["error"]["code"], -32602)
        self.assertIn("non-negative", resp["error"]["message"])

    def test_invalid_params_non_numeric_position(self):
        c = new_client(self)
        c.open(JSON_URI, '{"a": 1}')
        resp = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                "position": {"line": "zero", "character": 0}})
        self.assertEqual(resp["error"]["code"], -32602)

    def test_document_not_open(self):
        c = new_client(self)
        resp = c.request("textDocument/documentSymbol", {"textDocument": {"uri": "file:///ghost.json"}})
        self.assertEqual(resp["error"]["code"], -32602)
        self.assertIn("not open", resp["error"]["message"])

    def test_unknown_notification_is_ignored(self):
        c = new_client(self)
        c.notify("$/somethingUnknown", {"x": 1})
        c.notify("workspace/didChangeConfiguration", {"settings": {}})
        self.assertIsNone(c.request("shutdown")["result"])

    def test_batch_request_rejected(self):
        c = new_client(self)
        c.notify("noop")  # warm-up
        body = json.dumps([
            {"jsonrpc": "2.0", "id": 1, "method": "shutdown"},
            {"jsonrpc": "2.0", "id": 2, "method": "shutdown"},
        ]).encode()
        c.send_raw(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        resp = c.recv()
        self.assertIsNone(resp["id"])
        self.assertEqual(resp["error"]["code"], -32600)
        self.assertIn("batch", resp["error"]["message"])

    def test_non_object_message_rejected(self):
        for payload in (b"42", b'"hello"'):
            c = new_client(self)
            c.send_raw(b"Content-Length: %d\r\n\r\n" % len(payload) + payload)
            resp = c.recv()
            self.assertIsNone(resp["id"])
            self.assertEqual(resp["error"]["code"], -32600)

    def test_wrong_jsonrpc_version_rejected(self):
        c = new_client(self)
        c.send({"jsonrpc": "1.0", "id": 5, "method": "shutdown"})
        resp = c.recv()
        self.assertEqual(resp["id"], 5)
        self.assertEqual(resp["error"]["code"], -32600)
        self.assertIn("jsonrpc", resp["error"]["message"])

    def test_missing_method_with_id_rejected(self):
        c = new_client(self)
        c.send({"jsonrpc": "2.0", "id": 6})
        resp = c.recv()
        self.assertEqual(resp["id"], 6)
        self.assertEqual(resp["error"]["code"], -32600)

    def test_id_kind_invalid_rejected(self):
        c = new_client(self)
        c.send({"jsonrpc": "2.0", "id": {"bad": True}, "method": "shutdown"})
        resp = c.recv()
        self.assertIsNone(resp["id"])
        self.assertEqual(resp["error"]["code"], -32600)

    def test_string_id_preserved(self):
        c = new_client(self)
        c.send({"jsonrpc": "2.0", "id": "abc-1", "method": "shutdown"})
        resp = c.recv()
        self.assertEqual(resp["id"], "abc-1")
        self.assertIsNone(resp["result"])

    def test_cancel_request_returns_32800(self):
        c = new_client(self)
        c.notify("$/cancelRequest", {"id": 77})
        resp = c.request("textDocument/documentSymbol",
                         {"textDocument": {"uri": JSON_URI}}, req_id=77)
        self.assertEqual(resp["error"]["code"], -32800)
        self.assertIn("cancel", resp["error"]["message"])

    def test_initialize_defaults_with_null_params(self):
        c = LspClient()
        self.addCleanup(c.close)
        c.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": None})
        resp = c.recv()
        self.assertIn("capabilities", resp["result"])


# ---------------------------------------------------------------------------
# JSON documents: diagnostics flow, sync, features
# ---------------------------------------------------------------------------

class JsonDiagnosticsTests(unittest.TestCase):
    def test_open_valid_json_publishes_no_diagnostics(self):
        c = new_client(self)
        note = c.open(JSON_URI, JSON_SAMPLE, language_id="json")
        self.assertEqual(note["method"], "textDocument/publishDiagnostics")
        params = note["params"]
        self.assertEqual(params["uri"], JSON_URI)
        self.assertEqual(params["version"], 1)
        self.assertEqual(params["diagnostics"], [])

    def test_incremental_fix_clears_diagnostics(self):
        c = new_client(self)
        note = c.open(JSON_URI, '{\n  "a": 1,\n}\n', language_id="json")
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        self.assertEqual(diags[0]["range"], {"start": {"line": 2, "character": 0},
                                             "end": {"line": 2, "character": 1}})
        self.assertEqual(diags[0]["severity"], 1)
        self.assertEqual(diags[0]["code"], "json-syntax")
        self.assertEqual(diags[0]["source"], "clsp")
        self.assertIn("trailing comma", diags[0]["message"])
        note = c.change(JSON_URI, [{
            "range": {"start": {"line": 2, "character": 0}, "end": {"line": 2, "character": 1}},
            "text": '"b": 2\n}',
        }], version=2)
        self.assertEqual(note["params"]["version"], 2)
        self.assertEqual(note["params"]["diagnostics"], [])

    def test_full_text_change(self):
        c = new_client(self)
        c.open(JSON_URI, '{"a": 1}')
        note = c.change(JSON_URI, [{"text": '{"a": '}], version=2)
        self.assertEqual(len(note["params"]["diagnostics"]), 1)
        self.assertIn("unexpected end of input", note["params"]["diagnostics"][0]["message"])
        note = c.change(JSON_URI, [{"text": '{"a": 1}'}], version=3)
        self.assertEqual(note["params"]["diagnostics"], [])

    def test_multiple_changes_applied_in_order(self):
        c = new_client(self)
        c.open(JSON_URI, '{"items": [1, 2, 3]}')
        note = c.change(JSON_URI, [
            {"range": {"start": {"line": 0, "character": 18}, "end": {"line": 0, "character": 18}}, "text": ", 4"},
            {"range": {"start": {"line": 0, "character": 14}, "end": {"line": 0, "character": 15}}, "text": "20"},
        ], version=2)
        self.assertEqual(note["params"]["diagnostics"], [])
        syms = c.request("textDocument/documentSymbol", {"textDocument": {"uri": JSON_URI}})["result"]
        detail = syms[0]["detail"]
        self.assertEqual(detail, "array · 4 items")

    def test_insert_multiline_text(self):
        c = new_client(self)
        c.open(JSON_URI, '{"a": 1}')
        note = c.change(JSON_URI, [{
            "range": {"start": {"line": 0, "character": 7}, "end": {"line": 0, "character": 7}},
            "text": ',\n  "b": [true, false]',
        }], version=2)
        self.assertEqual(note["params"]["diagnostics"], [])
        syms = c.request("textDocument/documentSymbol", {"textDocument": {"uri": JSON_URI}})["result"]
        self.assertEqual([s["name"] for s in syms], ["a", "b"])
        self.assertEqual(syms[1]["range"]["start"]["line"], 1)

    def test_did_save_republishes_diagnostics(self):
        c = new_client(self)
        c.open(JSON_URI, '{"a": 1}')
        c.notify("textDocument/didSave", {"textDocument": {"uri": JSON_URI}})
        note = c.recv_notification("textDocument/publishDiagnostics")
        self.assertEqual(note["params"]["diagnostics"], [])
        c.notify("textDocument/didSave", {"textDocument": {"uri": JSON_URI}, "text": '{"a": }'})
        note = c.recv_notification("textDocument/publishDiagnostics")
        self.assertEqual(len(note["params"]["diagnostics"]), 1)

    def test_did_close_clears_diagnostics_and_drops_doc(self):
        c = new_client(self)
        c.open(JSON_URI, '{"a": 1,}')
        c.notify("textDocument/didClose", {"textDocument": {"uri": JSON_URI}})
        note = c.recv_notification("textDocument/publishDiagnostics")
        self.assertEqual(note["params"]["uri"], JSON_URI)
        self.assertEqual(note["params"]["diagnostics"], [])
        resp = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                "position": {"line": 0, "character": 2}})
        self.assertEqual(resp["error"]["code"], -32602)

    def test_duplicate_key_warning_and_clean_siblings(self):
        c = new_client(self)
        note = c.open(JSON_URI, '{"k": 1, "k": 2, "other": true}')
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        self.assertEqual(diags[0]["severity"], 2)
        self.assertEqual(diags[0]["code"], "duplicate-key")
        self.assertEqual(diags[0]["range"]["start"], {"line": 0, "character": 9})
        self.assertEqual(diags[0]["message"], 'duplicate key "k"')

    def test_error_catalog(self):
        cases = [
            ('{"a" 1}', "expected ':'"),
            ('[1, 2,]', "trailing comma in array"),
            ('{"a": "unterminated}', "unterminated string"),
            ('{"a": 01}', "leading zero"),
            ('{"a": tru}', "expected 'true'"),
            ('{"a": 1} extra', "unexpected trailing content"),
            ('{"a": [1, 2}', "expected ',' or ']'"),
            ('{"a": {"b": 1]', "expected ',' or '}'"),
            ('{"a": "bad \\q escape"}', "invalid escape sequence"),
            ('{"a": "\\u12"}', "invalid \\u escape (expected 4 hex digits)"),
            ('[', "unterminated array"),
            ('{', "unterminated object"),
        ]
        c = new_client(self)
        for i, (text, expected) in enumerate(cases):
            uri = f"file:///case{i}.json"
            note = c.open(uri, text)
            diags = note["params"]["diagnostics"]
            self.assertEqual(len(diags), 1, f"{text!r} -> {diags}")
            self.assertEqual(diags[0]["severity"], 1, text)
            self.assertEqual(diags[0]["code"], "json-syntax", text)
            self.assertIn(expected, diags[0]["message"], f"{text!r} -> {diags[0]['message']!r}")

    def test_utf16_diagnostic_range_with_emoji(self):
        c = new_client(self)
        text = '["😀😀", bad]'
        note = c.open(JSON_URI, text)
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        start = diags[0]["range"]["start"]
        expected_col = utf16_col(text[: text.index("bad")])
        self.assertEqual(start, {"line": 0, "character": expected_col})

    def test_utf16_incremental_edit_after_emoji(self):
        c = new_client(self)
        c.open(JSON_URI, '{"e": "😀😀"}')
        # positions: }{ " e " :   " = 7 units, two emoji = 4 units -> closing quote at 11
        note = c.change(JSON_URI, [{
            "range": {"start": {"line": 0, "character": 7}, "end": {"line": 0, "character": 11}},
            "text": "ok",
        }], version=2)
        self.assertEqual(note["params"]["diagnostics"], [])
        hover = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                 "position": {"line": 0, "character": 8}})
        self.assertIn("string · 2 chars", hover["result"]["contents"]["value"])

    def test_language_id_auto_detection(self):
        c = new_client(self)
        # no languageId: sniffs content (starts with '{' -> JSON)
        note = c.open("file:///mystery.txt", '{"a": }')
        self.assertEqual(len(note["params"]["diagnostics"]), 1)
        self.assertIn("unexpected character", note["params"]["diagnostics"][0]["message"])


class JsonFeatureTests(unittest.TestCase):
    def open_sample(self, c):
        c.open(JSON_URI, JSON_SAMPLE, language_id="json")

    def test_document_symbols_hierarchy(self):
        c = new_client(self)
        self.open_sample(c)
        syms = c.request("textDocument/documentSymbol", {"textDocument": {"uri": JSON_URI}})["result"]
        self.assertEqual([s["name"] for s in syms], ["users", "count", "nested"])
        users = syms[0]
        self.assertEqual(users["kind"], 18)  # Array
        self.assertEqual(users["detail"], "array · 2 items")
        self.assertEqual(users["selectionRange"], {"start": {"line": 1, "character": 2},
                                                   "end": {"line": 1, "character": 9}})
        self.assertEqual([s["name"] for s in users["children"]], ["name", "age", "name", "age"])
        self.assertEqual(users["children"][0]["kind"], 15)  # String
        self.assertEqual(users["children"][1]["kind"], 16)  # Number
        self.assertEqual(users["children"][0]["range"]["start"], {"line": 2, "character": 13})
        nested = syms[2]
        self.assertEqual(nested["kind"], 19)  # Object
        self.assertEqual([s["name"] for s in nested["children"]], ["enabled", "ratio", "note"])
        self.assertEqual([s["kind"] for s in nested["children"]], [17, 16, 21])

    def test_hover_on_key_and_values(self):
        c = new_client(self)
        self.open_sample(c)
        hover = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                 "position": {"line": 1, "character": 4}})["result"]
        md = hover["contents"]["value"]
        self.assertIn("JSON key", md)
        self.assertIn("array · 2 items", md)
        self.assertIn("$.users", md)
        self.assertEqual(hover["range"], {"start": {"line": 1, "character": 2}, "end": {"line": 1, "character": 9}})

        # number value on the nested object member
        line = JSON_SAMPLE.splitlines()[6]
        col = line.index("0.5") + 1
        hover = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                 "position": {"line": 6, "character": col}})["result"]
        self.assertIn("number · 0.5", hover["contents"]["value"])
        self.assertIn("$.nested.ratio", hover["contents"]["value"])

        # boolean value
        col = line.index("true")
        hover = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                 "position": {"line": 6, "character": col}})["result"]
        self.assertIn("boolean · true", hover["contents"]["value"])
        self.assertIn("$.nested.enabled", hover["contents"]["value"])

        # null value
        col = line.index("null") + 1
        hover = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                 "position": {"line": 6, "character": col}})["result"]
        self.assertIn("null", hover["contents"]["value"])
        self.assertIn("$.nested.note", hover["contents"]["value"])

    def test_hover_on_string_array_element_and_whitespace(self):
        c = new_client(self)
        self.open_sample(c)
        line = JSON_SAMPLE.splitlines()[2]
        col = line.index("ada") + 1
        hover = c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                 "position": {"line": 2, "character": col}})["result"]
        self.assertIn("JSON string · 3 chars", hover["contents"]["value"])
        self.assertIn("$.users[0].name", hover["contents"]["value"])
        self.assertIsNone(c.request("textDocument/hover", {"textDocument": {"uri": JSON_URI},
                                                           "position": {"line": 4, "character": 4}})["result"])

    def test_definition_and_references(self):
        c = new_client(self)
        c.open(JSON_URI, '{"id": 1, "child": {"id": 2}}', language_id="json")
        syms = c.request("textDocument/documentSymbol", {"textDocument": {"uri": JSON_URI}})["result"]
        second_id = syms[1]["children"][0]
        pos = second_id["selectionRange"]["start"]
        defn = c.request("textDocument/definition", {"textDocument": {"uri": JSON_URI},
                                                     "position": {"line": pos["line"], "character": pos["character"] + 1}})["result"]
        self.assertEqual(defn["uri"], JSON_URI)
        self.assertEqual(defn["range"], {"start": {"line": 0, "character": 1}, "end": {"line": 0, "character": 5}})
        refs = c.request("textDocument/references", {"textDocument": {"uri": JSON_URI},
                                                     "position": {"line": pos["line"], "character": pos["character"] + 1},
                                                     "context": {"includeDeclaration": True}})["result"]
        self.assertEqual(len(refs), 2)
        refs = c.request("textDocument/references", {"textDocument": {"uri": JSON_URI},
                                                     "position": {"line": pos["line"], "character": pos["character"] + 1},
                                                     "context": {"includeDeclaration": False}})["result"]
        self.assertEqual(len(refs), 1)
        # on a scalar value (not a key) there is no definition
        none = c.request("textDocument/definition", {"textDocument": {"uri": JSON_URI},
                                                     "position": {"line": 0, "character": 9}})["result"]
        self.assertIsNone(none)

    def test_references_across_documents(self):
        c = new_client(self)
        other = "file:///workspace/other.json"
        c.open(JSON_URI, '{"shared": {"shared": 1}}', language_id="json")
        c.open(other, '{"wrapper": {"shared": true}}', language_id="json")
        refs = c.request("textDocument/references", {"textDocument": {"uri": JSON_URI},
                                                     "position": {"line": 0, "character": 3},
                                                     "context": {"includeDeclaration": True}})["result"]
        self.assertEqual(len(refs), 3)
        self.assertEqual({r["uri"] for r in refs}, {JSON_URI, other})

    def test_completion_in_key_position(self):
        c = new_client(self)
        c.open(JSON_URI, '{\n  "users": [],\n  "count": 1\n}', language_id="json")
        text = '{\n  "users": [],\n  "count": 1,\n  "'
        uri = "file:///workspace/edit.json"
        c.open(uri, text, language_id="json")
        # cursor after the opening quote of a new key (line 3, column 3)
        result = c.request("textDocument/completion", {"textDocument": {"uri": uri},
                                                       "position": {"line": 3, "character": 3}})["result"]
        labels = [i["label"] for i in result["items"]]
        self.assertIn("users", labels)
        self.assertIn("count", labels)
        self.assertFalse(result["isIncomplete"])
        item = next(i for i in result["items"] if i["label"] == "users")
        self.assertEqual(item["kind"], 10)
        self.assertEqual(item["insertText"], "users")
        # outside a string (right after a comma) the quoted key form is offered
        bare = '{\n  "users": [],\n  '
        bare_uri = "file:///workspace/bare.json"
        c.open(bare_uri, bare, language_id="json")
        result = c.request("textDocument/completion", {"textDocument": {"uri": bare_uri},
                                                       "position": {"line": 2, "character": 2}})["result"]
        labels = [i["label"] for i in result["items"]]
        self.assertIn('"users"', labels)
        self.assertIn('"count"', labels)
        self.assertIn('""', labels)
        item = next(i for i in result["items"] if i["label"] == '"users"')
        self.assertEqual(item["insertText"], '"users"')

    def test_completion_in_value_position(self):
        c = new_client(self)
        text = '{"a": '
        c.open(JSON_URI, text, language_id="json")
        result = c.request("textDocument/completion", {"textDocument": {"uri": JSON_URI},
                                                       "position": {"line": 0, "character": len(text)}})["result"]
        labels = [i["label"] for i in result["items"]]
        for expected in ("true", "false", "null", "{}", "[]", '""', "0"):
            self.assertIn(expected, labels)
        # prefix filter: "tru" keeps only true
        c.change(JSON_URI, [{"text": '{"a": tru'}], version=2)
        result = c.request("textDocument/completion", {"textDocument": {"uri": JSON_URI},
                                                       "position": {"line": 0, "character": 9}})["result"]
        self.assertEqual([i["label"] for i in result["items"]], ["true"])

    def test_completion_workspace_key_filter_inside_string(self):
        c = new_client(self)
        c.open("file:///workspace/one.json", '{"alpha": 1, "alpine": 2, "beta": 3}', language_id="json")
        c.open(JSON_URI, '{"alpha": 1}', language_id="json")
        result = c.request("textDocument/completion", {"textDocument": {"uri": JSON_URI},
                                                       "position": {"line": 0, "character": 5}})["result"]
        labels = [i["label"] for i in result["items"]]
        self.assertIn("alpha", labels)
        self.assertIn("alpine", labels)
        self.assertNotIn("beta", labels)
        item = next(i for i in result["items"] if i["label"] == "alpha")
        self.assertEqual(item["insertText"], "alpha")

    def test_workspace_symbol_query(self):
        c = new_client(self)
        self.open_sample(c)
        result = c.request("workspace/symbol", {"query": "nam"})["result"]
        names = [s["name"] for s in result]
        self.assertEqual(names, ["name", "name"])
        for item in result:
            self.assertEqual(item["containerName"], "data.json")
            self.assertEqual(item["location"]["uri"], JSON_URI)
            self.assertEqual(item["kind"], 15)
        everything = c.request("workspace/symbol", {"query": ""})["result"]
        self.assertEqual(len(everything), 10)
        upper = c.request("workspace/symbol", {"query": "USERS"})["result"]
        self.assertEqual([s["name"] for s in upper], ["users"])


# ---------------------------------------------------------------------------
# C+ documents: diagnostics, symbols and features
# ---------------------------------------------------------------------------

class CplusDiagnosticsTests(unittest.TestCase):
    def test_valid_cplus_has_no_diagnostics(self):
        c = new_client(self)
        note = c.open(CP_URI, CP_SAMPLE, language_id="cplus")
        self.assertEqual(note["params"]["diagnostics"], [])

    def test_bracket_errors(self):
        c = new_client(self)
        note = c.open(CP_URI, "class Widget {\n    void run(void) {\n        int x = 1;\n    }\n")
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        self.assertEqual(diags[0]["severity"], 1)
        self.assertEqual(diags[0]["code"], "cplus-bracket")
        self.assertEqual(diags[0]["range"]["start"], {"line": 0, "character": 13})
        self.assertIn("unclosed '{'", diags[0]["message"])

    def test_unclosed_brace_and_paren(self):
        c = new_client(self)
        note = c.open(CP_URI, "int f(void) {\n    return (1 + 2;\n}\n")
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 2)
        self.assertEqual(diags[0]["code"], "cplus-bracket")
        self.assertIn("mismatched '}'", diags[0]["message"])
        self.assertEqual(diags[0]["range"]["start"], {"line": 2, "character": 0})
        self.assertIn("unclosed '('", diags[1]["message"])
        self.assertEqual(diags[1]["range"]["start"], {"line": 1, "character": 11})

    def test_unexpected_closing_bracket(self):
        c = new_client(self)
        note = c.open(CP_URI, "int f(void) {\n    return 1;\n}\n}\n")
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        self.assertIn("unexpected closing '}'", diags[0]["message"])
        self.assertEqual(diags[0]["range"]["start"], {"line": 3, "character": 0})

    def test_unterminated_string_and_char(self):
        c = new_client(self)
        note = c.open(CP_URI, 'static const char *s = "abc\nint x;\n')
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        self.assertEqual(diags[0]["code"], "cplus-lex")
        self.assertIn("unterminated string literal", diags[0]["message"])
        self.assertEqual(diags[0]["range"]["start"], {"line": 0, "character": 23})
        note = c.change(CP_URI, [{"text": "static char c = 'x\n"}], version=2)
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        self.assertIn("unterminated character literal", diags[0]["message"])

    def test_unterminated_block_comment(self):
        c = new_client(self)
        note = c.open(CP_URI, "int x = 1;\n/* never closed\nint y = 2;\n")
        diags = note["params"]["diagnostics"]
        self.assertEqual(len(diags), 1)
        self.assertEqual(diags[0]["code"], "cplus-lex")
        self.assertIn("unterminated block comment", diags[0]["message"])
        self.assertEqual(diags[0]["range"]["start"], {"line": 1, "character": 0})

    def test_did_change_fixes_error(self):
        c = new_client(self)
        note = c.open(CP_URI, "int f(void) {\n    return 1;\n")
        self.assertEqual(len(note["params"]["diagnostics"]), 1)
        note = c.change(CP_URI, [{"text": "int f(void) {\n    return 1;\n}\n"}], version=2)
        self.assertEqual(note["params"]["diagnostics"], [])

    def test_comments_and_strings_do_not_confuse_brackets(self):
        c = new_client(self)
        src = (
            '// } not a real brace\n'
            '/* ( [ { all inside a comment */\n'
            'static const char *s = "class Fake {";\n'
            'static char q = \'}\';\n'
            'int ok(void) { return 1; }\n'
        )
        note = c.open(CP_URI, src)
        self.assertEqual(note["params"]["diagnostics"], [])

    def test_extension_based_detection(self):
        c = new_client(self)
        note = c.open("file:///workspace/headers.h", '#define A 1\nint f(void) {\n')
        self.assertEqual(len(note["params"]["diagnostics"]), 1)
        self.assertEqual(note["params"]["diagnostics"][0]["code"], "cplus-bracket")


class CplusFeatureTests(unittest.TestCase):
    def open_sample(self, c, uri=CP_URI):
        c.open(uri, CP_SAMPLE, language_id="cplus")

    def test_document_symbols_outline(self):
        c = new_client(self)
        self.open_sample(c)
        syms = c.request("textDocument/documentSymbol", {"textDocument": {"uri": CP_URI}})["result"]
        top = {s["name"]: s for s in syms}
        self.assertIn("MAX_ITEMS", top)
        self.assertEqual(top["MAX_ITEMS"]["kind"], 14)
        self.assertEqual(top["MAX_ITEMS"]["selectionRange"], {"start": {"line": 0, "character": 8},
                                                              "end": {"line": 0, "character": 17}})
        self.assertIn("Point", top)
        self.assertEqual(top["Point"]["kind"], 23)  # Struct
        self.assertEqual([s["name"] for s in top["Point"]["children"]], ["x", "y"])
        self.assertIn("Buffer", top)
        buf = top["Buffer"]
        self.assertEqual(buf["kind"], 5)
        self.assertEqual(buf["range"]["start"], {"line": 6, "character": 0})
        self.assertEqual(buf["range"]["end"], {"line": 19, "character": 1})
        self.assertEqual(buf["selectionRange"]["start"], {"line": 6, "character": 6})
        kids = {s["name"]: s for s in buf["children"]}
        self.assertEqual(set(kids), {"data", "len", "Buffer", "drop", "push"})
        self.assertEqual(kids["data"]["kind"], 8)
        self.assertEqual(kids["Buffer"]["kind"], 9)
        self.assertEqual(kids["Buffer"]["detail"], "constructor")
        self.assertEqual(kids["drop"]["kind"], 6)
        self.assertEqual(kids["push"]["kind"], 6)
        self.assertEqual(kids["push"]["range"]["start"], {"line": 16, "character": 4})
        self.assertEqual(kids["push"]["selectionRange"]["start"], {"line": 16, "character": 8})
        self.assertIn("Mode", top)
        self.assertEqual(top["Mode"]["kind"], 10)
        self.assertEqual([s["name"] for s in top["Mode"]["children"]], ["MODE_FAST", "MODE_SAFE", "MODE_DEBUG"])
        self.assertIn("helper", top)
        self.assertEqual(top["helper"]["kind"], 12)
        self.assertIn("g_scratch", top)
        self.assertEqual(top["g_scratch"]["kind"], 13)
        # top-level order follows the source
        self.assertEqual([s["name"] for s in syms],
                         ["MAX_ITEMS", "Point", "Buffer", "Mode", "helper", "g_scratch"])

    def test_hover_class_function_and_unknown_identifier(self):
        c = new_client(self)
        self.open_sample(c)
        hover = c.request("textDocument/hover", {"textDocument": {"uri": CP_URI},
                                                 "position": {"line": 9, "character": 9}})["result"]
        md = hover["contents"]["value"]
        self.assertIn("C+ class", md)
        self.assertIn("`Buffer`", md)
        self.assertIn("declared at line 7", md)
        self.assertEqual(hover["range"], {"start": {"line": 9, "character": 4}, "end": {"line": 9, "character": 10}})

        hover = c.request("textDocument/hover", {"textDocument": {"uri": CP_URI},
                                                  "position": {"line": 23, "character": 15}})["result"]
        self.assertIn("C+ function", hover["contents"]["value"])
        self.assertIn("`helper`", hover["contents"]["value"])

        hover = c.request("textDocument/hover", {"textDocument": {"uri": CP_URI},
                                                  "position": {"line": 23, "character": 19}})["result"]
        self.assertIn("C+ identifier", hover["contents"]["value"])
        self.assertIn("`int`", hover["contents"]["value"])

        self.assertIsNone(c.request("textDocument/hover", {"textDocument": {"uri": CP_URI},
                                                           "position": {"line": 5, "character": 0}})["result"])

    def test_definition_within_document(self):
        c = new_client(self)
        self.open_sample(c)
        # 'Buffer' usage at line 9 (this->data) ... use the Buffer() call at line 9 char 5
        defn = c.request("textDocument/definition", {"textDocument": {"uri": CP_URI},
                                                     "position": {"line": 9, "character": 5}})["result"]
        self.assertEqual(defn, {"uri": CP_URI, "range": {"start": {"line": 6, "character": 6},
                                                         "end": {"line": 6, "character": 12}}})
        # local field usage resolves to its declaration
        line = CP_SAMPLE.splitlines()[11]
        col = line.index("len") + 1
        defn = c.request("textDocument/definition", {"textDocument": {"uri": CP_URI},
                                                     "position": {"line": 11, "character": col}})["result"]
        self.assertEqual(defn["range"]["start"], {"line": 8, "character": 11})
        # a keyword has no definition
        self.assertIsNone(c.request("textDocument/definition", {"textDocument": {"uri": CP_URI},
                                                                "position": {"line": 23, "character": 8}})["result"])

    def test_definition_cross_document(self):
        c = new_client(self)
        self.open_sample(c)
        lib = "file:///workspace/lib.cp"
        c.open(lib, "class Helper {\n    int value;\n};\n", language_id="cplus")
        user = "file:///workspace/user.cp"
        c.open(user, "static int run(void) {\n    Helper h;\n    return 0;\n}\n", language_id="cplus")
        defn = c.request("textDocument/definition", {"textDocument": {"uri": user},
                                                     "position": {"line": 1, "character": 6}})["result"]
        self.assertEqual(defn["uri"], lib)
        self.assertEqual(defn["range"], {"start": {"line": 0, "character": 6}, "end": {"line": 0, "character": 12}})
        hover = c.request("textDocument/hover", {"textDocument": {"uri": user},
                                                 "position": {"line": 1, "character": 6}})["result"]
        self.assertIn("C+ class", hover["contents"]["value"])
        self.assertIn("lib.cp", hover["contents"]["value"])

    def test_references_with_and_without_declaration(self):
        c = new_client(self)
        self.open_sample(c)
        line = CP_SAMPLE.splitlines()[23]
        col = line.index("helper") + 1
        refs = c.request("textDocument/references", {"textDocument": {"uri": CP_URI},
                                                     "position": {"line": 23, "character": col},
                                                     "context": {"includeDeclaration": True}})["result"]
        self.assertEqual(len(refs), 1)
        user = "file:///workspace/caller.cp"
        c.open(user, "static int run(void) {\n    return helper(2);\n}\n", language_id="cplus")
        refs = c.request("textDocument/references", {"textDocument": {"uri": user},
                                                     "position": {"line": 1, "character": 12},
                                                     "context": {"includeDeclaration": True}})["result"]
        self.assertEqual(len(refs), 2)
        self.assertEqual({r["uri"] for r in refs}, {user, CP_URI})
        refs = c.request("textDocument/references", {"textDocument": {"uri": user},
                                                     "position": {"line": 1, "character": 12},
                                                     "context": {"includeDeclaration": False}})["result"]
        self.assertEqual([r["uri"] for r in refs], [user])

    def test_completion_keywords_and_symbols(self):
        c = new_client(self)
        self.open_sample(c)
        # after "sta" -> static keyword (and g_scratch is filtered out)
        c.change(CP_URI, [{"text": "st"}], version=2)
        result = c.request("textDocument/completion", {"textDocument": {"uri": CP_URI},
                                                       "position": {"line": 0, "character": 2}})["result"]
        labels = [i["label"] for i in result["items"]]
        self.assertIn("static", labels)
        self.assertIn("struct", labels)
        self.assertNotIn("for", labels)
        # symbol completion filtered by prefix inside a function body
        src = "struct Widget {\n    int count;\n};\nint main(void) {\n    Wid\n}\n"
        c.change(CP_URI, [{"text": src}], version=3)
        result = c.request("textDocument/completion", {"textDocument": {"uri": CP_URI},
                                                       "position": {"line": 4, "character": 7}})["result"]
        labels = [i["label"] for i in result["items"]]
        self.assertIn("Widget", labels)
        item = next(i for i in result["items"] if i["label"] == "Widget")
        self.assertEqual(item["kind"], 7)  # CompletionItemKind.Class
        self.assertEqual(item["detail"], "struct")
        # cursor at an empty statement start lists methods of the doc
        result = c.request("textDocument/completion", {"textDocument": {"uri": CP_URI},
                                                       "position": {"line": 4, "character": 4}})["result"]
        kinds = {i["label"]: i["kind"] for i in result["items"]}
        self.assertEqual(kinds["Widget"], 7)
        self.assertEqual(kinds["count"], 5)
        self.assertEqual(kinds["struct"], 14)

    def test_workspace_symbols_across_cplus_docs(self):
        c = new_client(self)
        self.open_sample(c)
        c.open("file:///workspace/extra.cp", "class Extra {\n    void go(void) {}\n};\n", language_id="cplus")
        result = c.request("workspace/symbol", {"query": "ex"})["result"]
        names = sorted(s["name"] for s in result)
        self.assertEqual(names, ["Extra"])
        extra = next(s for s in result if s["name"] == "Extra")
        self.assertEqual(extra["kind"], 5)
        self.assertEqual(extra["containerName"], "extra.cp")
        self.assertEqual(extra["location"]["uri"], "file:///workspace/extra.cp")
        result = c.request("workspace/symbol", {"query": "cr"})["result"]
        self.assertEqual([s["name"] for s in result], ["g_scratch"])
        # query matches methods too
        result = c.request("workspace/symbol", {"query": "go"})["result"]
        self.assertEqual([s["name"] for s in result], ["go"])

    def test_language_id_overrides_extension(self):
        c = new_client(self)
        note = c.open("file:///workspace/notes.txt", CP_SAMPLE, language_id="cplus")
        self.assertEqual(note["params"]["diagnostics"], [])
        syms = c.request("textDocument/documentSymbol", {"textDocument": {"uri": "file:///workspace/notes.txt"}})["result"]
        self.assertIn("Buffer", [s["name"] for s in syms])


if __name__ == "__main__":
    unittest.main()
