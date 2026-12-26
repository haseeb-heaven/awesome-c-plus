"""Language-server tests for Fleam IDE.

Covers both halves of the JSON-RPC conversation:
  * `fleam-ide --lsp` spoken to directly (initialize, didOpen/didChange
    diagnostics from `c+ check`, completion, hover, definition), and
  * the IDE's own client driving that server: live diagnostics appear in the
    editor after an edit and flow into completion / hover / go-to-definition.
"""
import json
import os
import select
import shutil
import subprocess
import time
import unittest

from fleam_harness import DEMO, Session, TempProject, binary, env_with_tools


def frame(obj):
    body = json.dumps(obj).encode()
    return b"Content-Length: %d\r\n\r\n" % len(body) + body


class LspPeer:
    """Minimal JSON-RPC peer around `fleam-ide --lsp`."""

    def __init__(self, root):
        self.proc = subprocess.Popen(
            [str(binary()), "--lsp"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            env=env_with_tools(),
        )
        self.root = root
        self.seq = 0

    def send(self, obj):
        self.proc.stdin.write(frame(obj))
        self.proc.stdin.flush()

    def request(self, method, params):
        self.seq += 1
        self.send({"jsonrpc": "2.0", "id": self.seq, "method": method, "params": params})
        return self.seq

    def recv(self, timeout=40):
        r, _, _ = select.select([self.proc.stdout], [], [], timeout)
        if not r:
            return None
        hdr = b""
        while b"\r\n\r\n" not in hdr:
            c = self.proc.stdout.read(1)
            if not c:
                return None
            hdr += c
        n = int([l for l in hdr.decode().split("\r\n") if l.lower().startswith("content-length")][0].split(":")[1])
        return json.loads(self.proc.stdout.read(n))

    def wait_response(self, rid, timeout=60):
        t0 = time.time()
        while time.time() - t0 < timeout:
            m = self.recv(5)
            if m is None:
                continue
            if "id" in m and m.get("id") == rid:
                return m
        raise AssertionError("no response to request %s" % rid)

    def wait_diagnostics(self, uri, timeout=20):
        t0 = time.time()
        last = None
        while time.time() - t0 < timeout:
            m = self.recv(2)
            if m is None:
                continue
            if m.get("method") == "textDocument/publishDiagnostics" and m["params"]["uri"] == uri:
                last = m["params"]["diagnostics"]
                if last:
                    return last
            if m.get("method") == "textDocument/publishDiagnostics" and last is None:
                last = m["params"]["diagnostics"]
        return last if last is not None else []

    def close(self):
        try:
            self.proc.stdin.close()
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()


class LspServer(unittest.TestCase):
    def setUp(self):
        self.proj = TempProject()
        self.proj.write("geom.hp", "/* A point in the plane. */\ntypedef struct Point {\n    int x;\n    int y;\n} Point;\n\n/* Adds two integers. */\nstatic int add(int a, int b) {\n    return a + b;\n}\n\n/* Returns n!. */\nstatic int factorial(int n) {\n    int r = 1;\n    for (int i = 2; i <= n; i++) r *= i;\n    return r;\n}\n")
        self.main = self.proj.write("main.cp", '#include "geom.hp"\nint main(void) {\n    Point p;\n    p.x = add(1, 2);\n    return p.x;\n}\n')
        self.bad = self.proj.write("bad.cp", "int main(void) {\n    return missing_name;\n}\n")
        self.peer = LspPeer(str(self.proj.path))
        rid = self.peer.request("initialize", {"processId": None, "rootUri": "file://" + str(self.proj.path), "capabilities": {}})
        resp = self.peer.wait_response(rid)
        caps = resp["result"]["capabilities"]
        self.assertIn("completionProvider", caps)
        self.assertEqual(caps["hoverProvider"], True)
        self.assertEqual(caps["definitionProvider"], True)
        self.peer.send({"jsonrpc": "2.0", "method": "initialized", "params": {}})

    def tearDown(self):
        self.peer.close()
        self.proj.cleanup()

    def test_didopen_publishes_compiler_diagnostics(self):
        uri = "file://" + str(self.bad)
        self.peer.send({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": uri, "languageId": "cplus", "version": 1, "text": self.bad.read_text()}}})
        diags = self.peer.wait_diagnostics(uri)
        self.assertEqual(len(diags), 1)
        g = diags[0]
        self.assertEqual(g["severity"], 1)
        self.assertEqual(g["range"]["start"]["line"], 1)
        self.assertIn("missing_name", g["message"])

    def test_didchange_rechecks_and_clears(self):
        uri = "file://" + str(self.bad)
        self.peer.send({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": uri, "languageId": "cplus", "version": 1, "text": self.bad.read_text()}}})
        diags = self.peer.wait_diagnostics(uri)
        self.assertEqual(len(diags), 1)
        fixed = "int main(void) {\n    return 0;\n}\n"
        self.peer.send({"jsonrpc": "2.0", "method": "textDocument/didChange", "params": {"textDocument": {"uri": uri, "version": 2}, "contentChanges": [{"text": fixed}]}})
        diags = self.peer.wait_diagnostics(uri)
        self.assertEqual(diags, [])

    def test_completion_hover_definition(self):
        uri = "file://" + str(self.main)
        text = self.main.read_text()
        self.peer.send({"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": uri, "languageId": "cplus", "version": 1, "text": text}}})
        # completion right after "p." on line 4 (0-based line 3, character 6)
        rid = self.peer.request("textDocument/completion", {"textDocument": {"uri": uri}, "position": {"line": 3, "character": 6}})
        labels = {c["label"]: c for c in self.peer.wait_response(rid)["result"]["items"]}
        self.assertIn("x", labels)
        self.assertIn("y", labels)
        self.assertEqual(labels["y"]["kind"], 5)  # field
        # completion with a prefix
        rid = self.peer.request("textDocument/completion", {"textDocument": {"uri": uri}, "position": {"line": 3, "character": 13}})
        labels = [c["label"] for c in self.peer.wait_response(rid)["result"]["items"]]
        self.assertIn("add", labels)
        self.assertTrue(all(l.startswith("ad") for l in labels))
        # hover on "add"
        rid = self.peer.request("textDocument/hover", {"textDocument": {"uri": uri}, "position": {"line": 3, "character": 11}})
        hover = self.peer.wait_response(rid)["result"]["contents"]["value"]
        self.assertIn("add", hover)
        self.assertIn("Adds two integers", hover)
        # definition of add -> geom.hp line 7
        rid = self.peer.request("textDocument/definition", {"textDocument": {"uri": uri}, "position": {"line": 3, "character": 11}})
        loc = self.peer.wait_response(rid)["result"]
        self.assertTrue(loc["uri"].endswith("geom.hp"))
        self.assertEqual(loc["range"]["start"]["line"], 7)

    def test_shutdown(self):
        rid = self.peer.request("shutdown", None)
        self.assertEqual(self.peer.wait_response(rid)["result"], None)


class LiveDiagnostics(unittest.TestCase):
    def setUp(self):
        self.proj = TempProject()
        for f in DEMO.iterdir():
            if f.is_file() and f.suffix in (".cp", ".hp", ".json"):
                (self.proj.path / f.name).write_text(f.read_text())
        self.s = Session()

    def tearDown(self):
        self.s.close()
        self.proj.cleanup()

    def test_lsp_starts_and_marks_errors_as_you_type(self):
        self.s.cmd("root " + str(self.proj.path))
        s = self.s.cmd("waitlsp 5000")
        self.assertEqual(s["lsp"], 2, "the built-in language server reaches ready")
        self.s.cmd("open main.cp")
        r = self.s.cmd("waitdiag 5000")
        self.assertEqual(r["diags"], [], "the clean demo opens without errors")
        # introduce an error by typing inside "int i"
        self.s.cmd("goto 7:12")
        self.s.cmd("type z")
        r = self.s.cmd("waitdiag 6000")
        # clang reports the broken declaration and each later use of `i`
        self.assertGreaterEqual(len(r["diags"]), 1)
        self.assertTrue(all(d["line"] in (7, 8) for d in r["diags"]))
        self.assertIn("undeclared", r["diags"][0]["msg"])
        self.assertIn("error", self.s.cmd("console")["text"])
        # remove it again
        self.s.cmd("key ctrl+z")
        r = self.s.cmd("waitdiag 6000")
        self.assertEqual(r["diags"], [])

    def test_lsp_completion_hover_definition_from_the_ide(self):
        self.s.cmd("root " + str(self.proj.path))
        self.assertEqual(self.s.cmd("waitlsp 5000")["lsp"], 2)
        self.s.cmd("open main.cp")
        # hover over factorial on the printf line
        self.s.cmd("goto 8:36")
        r = self.s.cmd("hover")
        self.assertTrue(r["ok"])
        self.assertIn("factorial", r["text"])
        self.assertIn("Returns n!", r["text"])
        # go to definition of factorial
        r = self.s.cmd("goto_def")
        self.assertTrue(r["ok"])
        self.assertTrue(r["file"].endswith("mathx.hp"))
        self.assertEqual(r["line"], 11)
        # back returns to main.cp
        r = self.s.cmd("key alt+left")
        self.assertEqual(r["action"], "back")
        self.assertTrue(self.s.cmd("state")["path"].endswith("main.cp"))
        # completion after typing a prefix uses the server's answers
        self.s.cmd("goto 13:1")
        self.s.cmd("type fac")
        r = self.s.cmd("complete")
        labels = [c["label"] for c in r["cands"]]
        self.assertIn("factorial", labels)


if __name__ == "__main__":
    unittest.main()
