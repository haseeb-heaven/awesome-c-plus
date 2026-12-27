"""End-to-end tests for cstudio - the C+ development studio (IDE).

Covers the headless CLI (outline, highlight, diagnostics, build, test, search,
edit, config, themes), the pty terminal, the LSP server and client, the LLDB
debugger integration and the SDL3 window launcher.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cstudio"
BIN = PROJECT / "bin" / "cstudio"
DIST = PROJECT / "dist" / "cstudio-macos-arm64"
SAMPLE = PROJECT / "samples" / "hello-cplus"
SDK_BIN = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin"


def env_with_toolchain():
    env = dict(os.environ)
    parts = [str(SDK_BIN), env.get("PATH", "")]
    env["PATH"] = os.pathsep.join(parts)
    return env


def csa(*args, timeout=90, cwd=None):
    return subprocess.run([str(BIN), *args], capture_output=True, text=True, timeout=timeout,
                          env=env_with_toolchain(), cwd=cwd)


def setUpModule():
    if os.environ.get("CSTUDIO_SKIP_BUILD") == "1" and BIN.exists():
        return
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True,
                         env=env_with_toolchain())
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


class CliBasicsTest(unittest.TestCase):
    def test_binary_exists(self):
        self.assertTrue(BIN.exists(), "cstudio binary missing")
        self.assertGreater(BIN.stat().st_size, 50_000)

    def test_version(self):
        r = csa("--version")
        self.assertEqual(r.returncode, 0)
        self.assertIn("cstudio 0.1.0", r.stdout)
        self.assertIn("C+", r.stdout)

    def test_help_lists_features(self):
        r = csa("--help")
        self.assertEqual(r.returncode, 0)
        for flag in ("--outline", "--highlight", "--diagnostics", "--build", "--test",
                     "--search", "--edit", "--config", "--themes", "--lsp",
                     "--lsp-probe", "--term-probe", "--debug-probe", "--selftest"):
            self.assertIn(flag, r.stdout, f"{flag} missing from --help")

    def test_selftest(self):
        r = csa("--selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 13/13", r.stdout)

    def test_release_binary(self):
        if sys.platform != "darwin":
            self.skipTest("dist/cstudio-macos-arm64 is the committed macOS release binary")
        if not DIST.exists():
            self.skipTest("dist binary not built on this platform")
        r = subprocess.run([str(DIST), "--selftest"], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 13/13", r.stdout)

    def test_unknown_modes_are_reported(self):
        r = csa("--outline", "/nonexistent/nope.cp")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cannot open", r.stderr)

    def test_edit_missing_file_fails(self):
        r = csa("--edit", "/nonexistent/nope.cp", "--save")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cannot open", r.stderr)


class OutlineHighlightTest(unittest.TestCase):
    def test_outline_lists_symbols_with_lines(self):
        r = csa("--outline", str(SAMPLE / "src" / "greeter.cp"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"5:8\s+struct\s+Greeting")
        self.assertRegex(r.stdout, r"15:5\s+function\s+greeter_banner")
        self.assertRegex(r.stdout, r"22:5\s+function\s+greeter_twice")
        self.assertRegex(r.stdout, r"10:12\s+function\s+greeter_len")

    def test_outline_json(self):
        r = csa("--outline", str(SAMPLE / "src" / "greeter.cp"), "--json")
        self.assertEqual(r.returncode, 0, r.stderr)
        syms = json.loads(r.stdout)
        names = {s["name"]: s for s in syms}
        self.assertIn("greeter_banner", names)
        self.assertEqual(names["greeter_banner"]["kind"], "function")
        self.assertEqual(names["greeter_banner"]["line"], 15)
        self.assertEqual(names["Greeting"]["kind"], "struct")

    def test_highlight_token_kinds(self):
        r = csa("--highlight", str(SAMPLE / "src" / "greeter.cp"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertRegex(r.stdout, r"2:1 preproc #include")
        self.assertRegex(r.stdout, r"5:1 keyword struct")
        self.assertRegex(r.stdout, r"6:5 type char")
        self.assertRegex(r.stdout, r"15:5 func greeter_banner")
        self.assertIn("string", r.stdout)
        self.assertRegex(r.stdout, r"1:1 comment")

    def test_highlight_cpp_source_has_numbers_and_comments(self):
        r = csa("--highlight", str(PROJECT / "src" / "studio.h"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("comment", r.stdout)
        self.assertIn("number", r.stdout)


class DiagnosticsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="cstudio_test_"))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_diagnostics_on_broken_file(self):
        broken = self.tmp / "broken.cp"
        broken.write_text("#include <stdio.h>\nint main(void) {\n    int x = ;\n    return missing;\n}\n")
        r = csa("--diagnostics", str(broken))
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertRegex(r.stdout, r"broken\.cp:3:\d+: error: expected expression")
        self.assertRegex(r.stdout, r"broken\.cp:4:\d+: error: use of undeclared identifier 'missing'")

    def test_diagnostics_json(self):
        broken = self.tmp / "broken2.cp"
        broken.write_text("int main(void) { return nope; }\n")
        r = csa("--diagnostics", str(broken), "--json")
        self.assertEqual(r.returncode, 1)
        rows = [json.loads(line) for line in r.stdout.strip().splitlines()]
        self.assertGreaterEqual(len(rows), 1)
        self.assertEqual(rows[0]["severity"], "error")
        self.assertTrue(rows[0]["file"].endswith("broken2.cp"))
        self.assertGreaterEqual(rows[0]["line"], 1)

    def test_diagnostics_clean_file(self):
        good = self.tmp / "good.cp"
        good.write_text("int add(int a, int b) { return a + b; }\nint main(void) { return add(1, 2); }\n")
        r = csa("--diagnostics", str(good))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(r.stdout.strip(), "")

    def test_build_integration_failure_reports_diagnostics(self):
        (self.tmp / "build.sh").write_text("#!/usr/bin/env bash\nset -e\nc+ build src/main.cp --default --no-werror -o bin/app\n")
        (self.tmp / "src").mkdir()
        (self.tmp / "src" / "main.cp").write_text("int main(void) {\n    return undefined_symbol;\n}\n")
        os.chmod(self.tmp / "build.sh", 0o755)
        r = csa("--build", str(self.tmp))
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("BUILD FAILED", r.stdout)
        self.assertRegex(r.stdout, r"main\.cp:\d+:\d+: error: use of undeclared identifier 'undefined_symbol'")
        self.assertIn("1 diagnostics, 1 errors", r.stdout)

    def test_build_integration_sample_ok(self):
        r = csa("--build", str(SAMPLE), timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("BUILD OK", r.stdout)

    def test_build_negative_missing_build_script(self):
        empty = self.tmp / "empty"
        empty.mkdir()
        r = csa("--build", str(empty))
        # no build.sh, no entry: the default command is "true" and reports OK without diagnostics
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("BUILD OK", r.stdout)


class ProjectTest(unittest.TestCase):
    def test_config_sample(self):
        r = csa("--config", str(SAMPLE))
        self.assertEqual(r.returncode, 0)
        self.assertIn("name=hello-cplus", r.stdout)
        self.assertIn("entry=src/main.cp", r.stdout)
        self.assertIn("build=./build.sh", r.stdout)
        self.assertIn("lsp=(built-in)", r.stdout)
        self.assertIn("theme=dark", r.stdout)

    def test_search_hits_and_misses(self):
        r = csa("--search", str(SAMPLE), "greeter_banner")
        self.assertEqual(r.returncode, 0)
        self.assertIn("src/main.cp:8:", r.stdout)
        self.assertIn("src/greeter.cp:15:", r.stdout)
        miss = csa("--search", str(SAMPLE), "zzz_no_such_symbol_zzz")
        self.assertEqual(miss.returncode, 1)
        self.assertEqual(miss.stdout.strip(), "")

    def test_project_tests_run(self):
        r = csa("--test", str(SAMPLE), timeout=180)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("TEST PASS", r.stdout)
        self.assertIn("Ran 1 test", r.stdout)

    def test_test_failure_reported(self):
        tmp = Path(tempfile.mkdtemp(prefix="cstudio_tf_"))
        try:
            (tmp / "test.sh").write_text("#!/usr/bin/env bash\necho 'not ok'\nexit 1\n")
            os.chmod(tmp / "test.sh", 0o755)
            r = csa("--test", str(tmp), timeout=60)
            self.assertEqual(r.returncode, 1)
            self.assertIn("TEST FAIL", r.stdout)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_themes(self):
        r = csa("--themes")
        self.assertEqual(r.returncode, 0)
        for name in ("theme=dark", "theme=midnight", "theme=paper"):
            self.assertIn(name, r.stdout)
        self.assertIn("syntax=keyword:", r.stdout)


class EditTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="cstudio_edit_"))
        self.file = self.tmp / "note.cp"
        self.file.write_text("int alpha(void) { return 1; }\nint beta(void) { return alpha() + alpha(); }\n")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_replace_one_and_save(self):
        r = csa("--edit", str(self.file), "--replace", "alpha", "gamma", "--save")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("changed=1 saved=1", r.stdout)
        text = self.file.read_text()
        self.assertIn("int gamma(void)", text)
        self.assertIn("alpha() + alpha()", text)

    def test_replace_all_and_save(self):
        r = csa("--edit", str(self.file), "--all-replace", "alpha", "gamma", "--save")
        self.assertEqual(r.returncode, 0)
        self.assertIn("changed=3", r.stdout)
        text = self.file.read_text()
        self.assertNotIn("alpha", text)
        self.assertIn("gamma() + gamma()", text)

    def test_replace_without_match_changes_nothing(self):
        r = csa("--edit", str(self.file), "--replace", "not_there", "x", "--save")
        self.assertEqual(r.returncode, 0)
        self.assertIn("changed=0", r.stdout)
        self.assertIn("alpha", self.file.read_text())


class LspServerTest(unittest.TestCase):
    """Drives the built-in C+ language server over stdio JSON-RPC."""

    def setUp(self):
        self.proc = subprocess.Popen([str(BIN), "--lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL, env=env_with_toolchain(), bufsize=0)

    def tearDown(self):
        try:
            self.proc.terminate()
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()
        for stream in (self.proc.stdin, self.proc.stdout):
            try:
                if stream is not None:
                    stream.close()
            except Exception:
                pass

    def send(self, obj):
        body = json.dumps(obj).encode()
        self.proc.stdin.write(f"Content-Length: {len(body)}\r\n\r\n".encode() + body)
        self.proc.stdin.flush()

    def read(self, timeout=30):
        import select
        header = b""
        end = time.time() + timeout
        while b"\r\n\r\n" not in header:
            if time.time() > end:
                raise TimeoutError("no LSP header")
            r, _, _ = select.select([self.proc.stdout], [], [], 0.2)
            if not r:
                continue
            ch = self.proc.stdout.read(1)
            if not ch:
                raise EOFError("server closed")
            header += ch
        length = None
        for line in header.decode().split("\r\n"):
            if line.lower().startswith("content-length:"):
                length = int(line.split(":")[1].strip())
        if length is None:
            raise ValueError("missing Content-Length")
        data = b""
        while len(data) < length:
            chunk = self.proc.stdout.read(length - len(data))
            if not chunk:
                raise EOFError("truncated body")
            data += chunk
        return json.loads(data)

    def open_doc(self, uri, text):
        self.send({"jsonrpc": "2.0", "method": "textDocument/didOpen",
                   "params": {"textDocument": {"uri": uri, "languageId": "cplus", "version": 1, "text": text}}})

    def wait_for(self, predicate, timeout=40):
        end = time.time() + timeout
        seen = []
        while time.time() < end:
            msg = self.read(timeout=max(1, end - time.time()))
            seen.append(msg)
            if predicate(msg):
                return msg, seen
        raise AssertionError(f"no matching LSP message; saw {seen}")

    def test_initialize_document_symbol_hover_definition(self):
        self.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"processId": None, "capabilities": {}}})
        init = self.read()
        self.assertEqual(init["id"], 1)
        caps = init["result"]["capabilities"]
        self.assertTrue(caps["documentSymbolProvider"])
        self.assertTrue(caps["hoverProvider"])
        self.assertTrue(caps["definitionProvider"])
        self.assertEqual(caps["textDocumentSync"], 1)
        self.assertEqual(init["result"]["serverInfo"]["name"], "cstudio-lsp")
        self.send({"jsonrpc": "2.0", "method": "initialized", "params": {}})

        path = SAMPLE / "src" / "greeter.cp"
        uri = f"file://{path}"
        self.open_doc(uri, path.read_text())
        diag_msg, _ = self.wait_for(lambda m: m.get("method") == "textDocument/publishDiagnostics")
        self.assertEqual(diag_msg["params"]["uri"], uri)
        self.assertEqual(diag_msg["params"]["diagnostics"], [])

        self.send({"jsonrpc": "2.0", "id": 2, "method": "textDocument/documentSymbol",
                   "params": {"textDocument": {"uri": uri}}})
        syms_msg, _ = self.wait_for(lambda m: m.get("id") == 2)
        names = [s["name"] for s in syms_msg["result"]]
        self.assertIn("greeter_banner", names)
        self.assertIn("Greeting", names)
        banner = next(s for s in syms_msg["result"] if s["name"] == "greeter_banner")
        self.assertEqual(banner["kind"], 12)
        line0 = banner["selectionRange"]["start"]["line"]
        ch0 = banner["selectionRange"]["start"]["character"]

        self.send({"jsonrpc": "2.0", "id": 3, "method": "textDocument/hover",
                   "params": {"textDocument": {"uri": uri}, "position": {"line": line0, "character": ch0 + 1}}})
        hover, _ = self.wait_for(lambda m: m.get("id") == 3)
        self.assertIn("greeter_banner", hover["result"]["contents"]["value"])
        self.assertIn("function", hover["result"]["contents"]["value"])

        self.send({"jsonrpc": "2.0", "id": 4, "method": "textDocument/definition",
                   "params": {"textDocument": {"uri": uri}, "position": {"line": line0, "character": ch0 + 1}}})
        defn, _ = self.wait_for(lambda m: m.get("id") == 4)
        self.assertEqual(defn["result"]["uri"], uri)
        self.assertEqual(defn["result"]["range"]["start"]["line"], line0)

        # cross-file definition: greeter_banner called from main.cp resolves to greeter.cp
        main_path = SAMPLE / "src" / "main.cp"
        main_uri = f"file://{main_path}"
        self.open_doc(main_uri, main_path.read_text())
        self.send({"jsonrpc": "2.0", "id": 5, "method": "textDocument/definition",
                   "params": {"textDocument": {"uri": main_uri},
                              "position": {"line": 7, "character": 14}}})
        defn2, _ = self.wait_for(lambda m: m.get("id") == 5)
        self.assertIn("greeter.cp", defn2["result"]["uri"])
        self.assertEqual(defn2["result"]["range"]["start"]["line"], 14)

        self.send({"jsonrpc": "2.0", "id": 6, "method": "shutdown", "params": None})
        shut, _ = self.wait_for(lambda m: m.get("id") == 6)
        self.assertEqual(shut["result"], None)
        self.send({"jsonrpc": "2.0", "method": "exit"})
        self.assertEqual(self.proc.wait(timeout=10), 0)

    def test_diagnostics_published_for_broken_document(self):
        self.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        self.read()
        uri = "file:///tmp/cstudio_lsp_broken.cp"
        self.open_doc(uri, "int main(void) {\n    int x = ;\n    return missing_name;\n}\n")
        msg, _ = self.wait_for(lambda m: m.get("method") == "textDocument/publishDiagnostics", timeout=60)
        diags = msg["params"]["diagnostics"]
        self.assertGreaterEqual(len(diags), 2)
        first = diags[0]
        self.assertEqual(first["severity"], 1)
        self.assertEqual(first["source"], "c+")
        self.assertEqual(first["range"]["start"]["line"], 1)
        self.assertIn("expected expression", first["message"])

    def test_did_change_updates_diagnostics(self):
        self.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        self.read()
        uri = "file:///tmp/cstudio_lsp_change.cp"
        self.open_doc(uri, "int ok(void) { return 1; }\n")
        first, _ = self.wait_for(lambda m: m.get("method") == "textDocument/publishDiagnostics", timeout=60)
        self.assertEqual(first["params"]["diagnostics"], [])
        self.send({"jsonrpc": "2.0", "method": "textDocument/didChange",
                   "params": {"textDocument": {"uri": uri, "version": 2},
                              "contentChanges": [{"text": "int ok(void) { return nope; }\n"}]}})
        second, _ = self.wait_for(lambda m: m.get("method") == "textDocument/publishDiagnostics" and m["params"]["diagnostics"], timeout=60)
        self.assertGreaterEqual(len(second["params"]["diagnostics"]), 1)

    def test_unknown_method_returns_error(self):
        self.send({"jsonrpc": "2.0", "id": 9, "method": "textDocument/formatting", "params": {}})
        msg = self.read()
        self.assertEqual(msg["id"], 9)
        self.assertEqual(msg["error"]["code"], -32601)
        self.assertIn("Method not found", msg["error"]["message"])

    def test_hover_without_symbol_returns_null(self):
        self.send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        self.read()
        uri = "file:///tmp/cstudio_lsp_empty.cp"
        self.open_doc(uri, "int alpha(void) { return 1; }\n")
        self.send({"jsonrpc": "2.0", "id": 2, "method": "textDocument/hover",
                   "params": {"textDocument": {"uri": uri}, "position": {"line": 10, "character": 0}}})
        msg, _ = self.wait_for(lambda m: m.get("id") == 2)
        self.assertIsNone(msg["result"])


class LspClientProbeTest(unittest.TestCase):
    def test_probe_against_builtin_server(self):
        r = csa("--lsp-probe", str(SAMPLE / "src" / "greeter.cp"))
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = [json.loads(x) for x in r.stdout.strip().splitlines()]
        init, syms, hover, defn, diags = lines[0], lines[1], lines[2], lines[3], lines[4]
        self.assertTrue(init["initialize"])
        self.assertIn("documentSymbolProvider", init["capabilities"][0])
        self.assertEqual(syms["symbols"], 4)
        self.assertIn("Greeting", hover["hover"])
        self.assertIn("greeter.cp", defn["definition"])
        self.assertEqual(diags["diagnostics"], 0)

    def test_probe_reports_diagnostics_for_broken_file(self):
        tmp = Path(tempfile.mkdtemp(prefix="cstudio_probe_"))
        try:
            f = tmp / "bad.cp"
            f.write_text("int main(void) { return missing; }\n")
            r = csa("--lsp-probe", str(f))
            self.assertEqual(r.returncode, 0, r.stderr)
            lines = [json.loads(x) for x in r.stdout.strip().splitlines()]
            self.assertGreaterEqual(lines[4]["diagnostics"], 1)
            self.assertIn("undeclared identifier", lines[4]["first"])
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_probe_with_explicit_server_command(self):
        server = f"{BIN} --lsp"
        r = csa("--lsp-probe", str(SAMPLE / "src" / "greeter.cp"), "--server", server)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('"symbols":4', r.stdout)


class PtyTest(unittest.TestCase):
    def test_term_probe_captures_output(self):
        r = csa("--term-probe", "printf pty-e2e; exit 0")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("pty-e2e", r.stdout)
        self.assertIn("TERM_EXIT 0", r.stdout)

    def test_term_probe_reports_failure(self):
        r = csa("--term-probe", "echo failing; exit 3")
        self.assertEqual(r.returncode, 1)
        self.assertIn("TERM_EXIT 3", r.stdout)

    def test_term_probe_needs_command(self):
        r = csa("--term-probe")
        self.assertEqual(r.returncode, 1)
        self.assertIn("needs a command", r.stderr)


@unittest.skipUnless(sys.platform == "darwin" and Path("/usr/bin/lldb").exists(), "LLDB is macOS-only here")
class DebuggerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if shutil.which("clang") is None:
            raise unittest.SkipTest("clang not available")
        cls.tmp_project = Path(tempfile.mkdtemp(prefix="cstudio_dbg_"))
        (cls.tmp_project / "src").mkdir()
        (cls.tmp_project / "build.sh").write_text("#!/usr/bin/env bash\nexit 0\n")
        os.chmod(cls.tmp_project / "build.sh", 0o755)
        (cls.tmp_project / ".cstudio.json").write_text('{"name":"dbg","entry":"src/main.cp","build":"./build.sh","test":"true"}')
        (cls.tmp_project / "src" / "main.cp").write_text(
            "#include <stdio.h>\n"
            "int double_it(int v) {\n"
            "    int r = v * 2;\n"
            "    return r;\n"
            "}\n"
            "int main(void) {\n"
            "    int value = 21;\n"
            "    int total = double_it(value);\n"
            "    printf(\"total=%d\\n\", total);\n"
            "    return 0;\n"
            "}\n"
        )

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp_project, ignore_errors=True)

    def test_debug_info_builds_binary(self):
        r = csa("--debug-info", str(self.tmp_project), timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        binary = Path(r.stdout.strip().splitlines()[-1])
        self.assertTrue(binary.exists(), f"debug binary missing: {binary}")

    def test_debug_probe_hits_breakpoint_and_reads_locals(self):
        r = csa("--debug-probe", str(self.tmp_project), "src/main.cp", "8", timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        info = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertTrue(info["breakpoint"], "breakpoint not set")
        self.assertTrue(info["stopped"], "process did not stop")
        self.assertEqual(info["file"], "main.cp")
        self.assertEqual(info["line"], 8)
        self.assertEqual(info["func"], "main")
        joined = " ".join(info["vars"])
        self.assertIn("value", joined)
        self.assertIn("21", joined)
        self.assertTrue(any("main" in line for line in info["backtrace"]))

    def test_debug_probe_negative_bad_project(self):
        empty = self.tmp_project / "empty"
        empty.mkdir(exist_ok=True)
        r = csa("--debug-probe", str(empty), "src/main.cp", "1", timeout=60)
        self.assertNotEqual(r.returncode, 0)


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI launch check runs on macOS only")
class GuiLaunchTest(unittest.TestCase):
    def test_launches_window_with_project_title(self):
        skip_if_locked(self)
        if shutil.which("osascript") is None:
            self.skipTest("osascript not available")
        proc = subprocess.Popen([str(BIN), str(SAMPLE)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                env=env_with_toolchain())
        try:
            title = ""
            for _ in range(60):
                time.sleep(0.25)
                script = ('tell application "System Events" to tell (first process whose unix id is '
                          f'{proc.pid}) to get name of window 1')
                r = subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
                if r.returncode == 0 and r.stdout.strip():
                    title = r.stdout.strip()
                    break
            self.assertEqual(title, "cstudio - hello-cplus", f"window title was {title!r}")
            self.assertIsNone(proc.poll(), "cstudio exited early")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    unittest.main()
