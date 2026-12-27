#!/usr/bin/env python3
"""End-to-end tests for cpostman — the C+ API development studio.

Covers the headless CLI (url parse, snippet export, send, collections,
environments, history), the libcurl transport against a local loopback test
server (GET/POST/PUT/PATCH/DELETE/HEAD, JSON/form/raw bodies, auth helpers,
redirects, HTTP error statuses, timeouts, refused connections), negative
cases, and on macOS the SDL3 studio GUI (screenshot + window).

Zero external network: every request goes to an ephemeral 127.0.0.1 server.
Run:  python3 -m pytest tests/cpostman -q   (or python3 -m unittest ...)
Set CPOSTMAN_SKIP_BUILD=1 to reuse an existing apps/cpostman/bin/cpostman.
"""
import base64
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cpostman"
BIN = PROJECT / "bin" / "cpostman"
DIST = PROJECT / "dist" / "cpostman-macos-arm64"


class ApiHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def _write(self, code, body, ctype="application/json", extra=None):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("X-Custom", "hello-from-cpostman-test")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _echo(self, method):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n).decode("utf-8", "replace") if n else ""
        self._write(200, {
            "method": method,
            "path": self.path,
            "body": raw,
            "headers": {k.lower(): v for k, v in self.headers.items()},
            "auth": self.headers.get("Authorization", ""),
        })

    def do_GET(self):
        p = urlparse(self.path)
        q = parse_qs(p.query)
        if p.path == "/slow":
            time.sleep(float(q.get("s", ["3"])[0]))
            self._write(200, {"slow": True})
        elif p.path == "/status/404":
            self._write(404, {"error": "not found"})
        elif p.path == "/status/500":
            self._write(500, {"error": "boom"})
        elif p.path == "/text":
            self._write(200, "plain text body", "text/plain; charset=utf-8")
        elif p.path == "/users":
            self._write(200, {"users": [{"id": 1, "name": "Ada"}, {"id": 2, "name": "Grace"}], "total": 2})
        elif p.path == "/redirect":
            self._write(302, b"", "text/plain", {"Location": "/get?from=redirect"})
        elif p.path == "/big":
            n = int(q.get("n", ["100"])[0])
            self._write(200, {"items": [{"id": i, "name": "item-%d" % i} for i in range(n)]})
        else:
            self._echo("GET")

    def do_HEAD(self):
        self._write(200, b"", "application/json")

    def do_POST(self):
        self._echo("POST")

    def do_PUT(self):
        self._echo("PUT")

    def do_PATCH(self):
        self._echo("PATCH")

    def do_DELETE(self):
        self._echo("DELETE")

    def do_OPTIONS(self):
        self._echo("OPTIONS")


SERVER = None
BASE = ""
TMPROOT = None
ENV = None


def setUpModule():
    global SERVER, BASE, TMPROOT, ENV
    if not (os.environ.get("CPOSTMAN_SKIP_BUILD") == "1" and BIN.exists()):
        res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True, timeout=600)
        if res.returncode != 0:
            raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")
    TMPROOT = tempfile.mkdtemp(prefix="cpostman_tests_")
    SERVER = ThreadingHTTPServer(("127.0.0.1", 0), ApiHandler)
    SERVER.daemon_threads = True
    BASE = f"http://127.0.0.1:{SERVER.server_address[1]}"
    threading.Thread(target=SERVER.serve_forever, daemon=True).start()
    ENV = os.environ.copy()
    ENV["CPOSTMAN_WORKSPACE"] = str(Path(TMPROOT) / "no-such-workspace.json")


def tearDownModule():
    global SERVER
    if SERVER is not None:
        SERVER.shutdown()
        SERVER.server_close()
    if TMPROOT and os.path.isdir(TMPROOT):
        shutil.rmtree(TMPROOT, ignore_errors=True)


def run_cli(args, timeout=30, env=None):
    e = dict(ENV)
    if env:
        e.update(env)
    return subprocess.run([str(BIN), *args], capture_output=True, text=True, timeout=timeout, env=e)


def new_ws(name):
    p = Path(TMPROOT) / f"{name}.json"
    if p.exists():
        p.unlink()
    return str(p)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class CliBasicsTest(unittest.TestCase):
    def test_help_lists_commands(self):
        r = run_cli(["--help"])
        self.assertEqual(r.returncode, 0)
        for word in ("send", "snippet", "collection run", "env set", "history", "url parse", "selftest", "gui"):
            self.assertIn(word, r.stdout)

    def test_version(self):
        r = run_cli(["--version"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("cpostman 1.0.0", r.stdout)
        self.assertIn("libcurl", r.stdout)

    def test_selftest_passes(self):
        r = run_cli(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 36/36", r.stdout)

    def test_release_binary_present_and_works(self):
        if sys.platform != "darwin":
            self.skipTest("dist/cpostman-macos-arm64 is the committed macOS release binary")
        self.assertTrue(DIST.exists(), f"missing release binary {DIST}")
        self.assertTrue(os.access(DIST, os.X_OK), "release binary is not executable")
        r = subprocess.run([str(DIST), "--selftest"], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 36/36", r.stdout)

    def test_unknown_command(self):
        r = run_cli(["frobnicate"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown command", r.stderr)


class UrlAndSnippetTest(unittest.TestCase):
    def test_url_parse_full(self):
        r = run_cli(["url", "parse", "https://api.example.com:8443/v1/users?page=2&q=ada%20l"])
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        self.assertEqual(d["scheme"], "https")
        self.assertEqual(d["host"], "api.example.com")
        self.assertEqual(d["port"], 8443)
        self.assertTrue(d["portExplicit"])
        self.assertEqual(d["path"], "/v1/users")
        self.assertEqual(d["origin"], "https://api.example.com:8443")
        self.assertEqual(d["query"], [{"key": "page", "value": "2"}, {"key": "q", "value": "ada l"}])

    def test_url_parse_defaults_and_fragment(self):
        r = run_cli(["url", "parse", "example.com/users#frag"])
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        self.assertEqual(d["scheme"], "http")
        self.assertEqual(d["port"], 80)
        self.assertFalse(d["portExplicit"])
        self.assertEqual(d["path"], "/users")
        self.assertEqual(d["query"], [])

    def test_url_parse_rejects_bad_urls(self):
        for bad, needle in [("ftp://x/y", "unsupported scheme"), ("http://h:99999/", "port out of range"),
                            ("http://h:abc/", "port is not a number"), ("   ", "empty URL")]:
            r = run_cli(["url", "parse", bad])
            self.assertEqual(r.returncode, 2, bad)
            self.assertIn(needle, r.stderr, bad)

    def test_snippet_get(self):
        r = run_cli(["snippet", f"{BASE}/get", "-q", "page=2", "-H", "Accept: application/json", "-k"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"curl -X GET '{BASE}/get?page=2'", r.stdout)
        self.assertIn("-H 'Accept: application/json'", r.stdout)
        self.assertIn("--insecure", r.stdout)
        self.assertIn("--max-time 30", r.stdout)

    def test_snippet_post_with_auth(self):
        r = run_cli(["snippet", "-X", "POST", f"{BASE}/post", "-d", '{"a":1}', "--auth", "basic:ada:pw"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("curl -X POST", r.stdout)
        self.assertIn("-H 'Authorization: Basic YWRhOnB3'", r.stdout)
        self.assertIn("-H 'Content-Type: application/json'", r.stdout)
        self.assertIn("--data '{\"a\":1}'", r.stdout)

    def test_snippet_apikey_query(self):
        r = run_cli(["snippet", f"{BASE}/get?x=1", "--auth", "apikey-query:api_key:secret"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"'{BASE}/get?x=1&api_key=secret'", r.stdout)

    def test_snippet_undefined_variable(self):
        r = run_cli(["snippet", "{{nope}}/users"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("undefined variable", r.stderr)


class SendTest(unittest.TestCase):
    def send_json(self, *args):
        r = run_cli(["send", *args, "--json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        return json.loads(r.stdout)

    def test_get_with_query_and_headers(self):
        d = self.send_json(f"{BASE}/get", "-q", "page=2", "-q", "q=ada lovelace", "-H", "X-Trace: t-1")
        self.assertTrue(d["ok"])
        self.assertEqual(d["status"], 200)
        self.assertEqual(d["reason"], "OK")
        body = json.loads(d["body"])
        self.assertEqual(body["method"], "GET")
        self.assertIn("page=2&q=ada%20lovelace", body["path"])
        self.assertEqual(body["headers"]["x-trace"], "t-1")
        self.assertEqual(body["headers"]["user-agent"], "cpostman/1.0.0")
        self.assertIn("application/json", d["contentType"])
        self.assertEqual(d["method"], "GET")
        self.assertGreater(d["bytes"], 20)
        self.assertGreaterEqual(d["ms"], 0.0)

    def test_post_json_with_bearer(self):
        d = self.send_json("-X", "POST", f"{BASE}/post", "-d", '{"name":"Ada"}', "--auth", "bearer:tok123")
        body = json.loads(d["body"])
        self.assertEqual(d["status"], 200)
        self.assertEqual(body["method"], "POST")
        self.assertEqual(body["body"], '{"name":"Ada"}')
        self.assertEqual(body["headers"]["content-type"], "application/json")
        self.assertEqual(body["auth"], "Bearer tok123")

    def test_post_form_body(self):
        d = self.send_json("-X", "POST", f"{BASE}/post", "-d", "a=1&b=two", "--body-mode", "form")
        body = json.loads(d["body"])
        self.assertEqual(body["headers"]["content-type"], "application/x-www-form-urlencoded")
        self.assertEqual(body["body"], "a=1&b=two")

    def test_post_raw_body(self):
        d = self.send_json("-X", "POST", f"{BASE}/post", "-d", "hello raw", "--body-mode", "raw")
        body = json.loads(d["body"])
        self.assertEqual(body["headers"]["content-type"], "text/plain")
        self.assertEqual(body["body"], "hello raw")

    def test_post_without_body(self):
        d = self.send_json("-X", "POST", f"{BASE}/post", "-d", "ignored", "--body-mode", "none")
        body = json.loads(d["body"])
        self.assertEqual(body["method"], "POST")
        self.assertEqual(body["body"], "")

    def test_basic_auth(self):
        d = self.send_json(f"{BASE}/get", "--auth", "basic:ada:pw")
        body = json.loads(d["body"])
        self.assertEqual(body["auth"], "Basic " + base64.b64encode(b"ada:pw").decode())

    def test_apikey_header(self):
        d = self.send_json(f"{BASE}/get", "--auth", "apikey:X-Api-Key:s3cret")
        body = json.loads(d["body"])
        self.assertEqual(body["headers"]["x-api-key"], "s3cret")

    def test_apikey_query(self):
        d = self.send_json(f"{BASE}/get", "--auth", "apikey-query:key:val")
        body = json.loads(d["body"])
        self.assertEqual(body["path"], "/get?key=val")

    def test_http_error_statuses_are_reported(self):
        d = self.send_json(f"{BASE}/status/404")
        self.assertTrue(d["ok"])
        self.assertEqual(d["status"], 404)
        self.assertEqual(d["reason"], "Not Found")
        d = self.send_json(f"{BASE}/status/500")
        self.assertEqual(d["status"], 500)
        self.assertEqual(d["reason"], "Internal Server Error")

    def test_redirect_is_followed(self):
        d = self.send_json(f"{BASE}/redirect")
        self.assertEqual(d["status"], 200)
        body = json.loads(d["body"])
        self.assertEqual(body["path"], "/get?from=redirect")

    def test_head_request(self):
        d = self.send_json("-X", "HEAD", f"{BASE}/get")
        self.assertEqual(d["status"], 200)
        self.assertEqual(d["body"], "")
        self.assertEqual(d["bytes"], 0)

    def test_all_methods_reach_the_server(self):
        for method in ("PUT", "PATCH", "DELETE", "OPTIONS"):
            d = self.send_json("-X", method, f"{BASE}/echo")
            self.assertEqual(json.loads(d["body"])["method"], method)

    def test_plain_text_response(self):
        r = run_cli(["send", f"{BASE}/text"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("HTTP 200 OK", r.stdout)
        self.assertIn("X-Custom: hello-from-cpostman-test", r.stdout)
        self.assertIn("plain text body", r.stdout)

    def test_pretty_and_raw_output(self):
        pretty = run_cli(["send", f"{BASE}/users"])
        self.assertEqual(pretty.returncode, 0, pretty.stderr)
        self.assertIn("\n{\n  \"users\": [\n", pretty.stdout)
        raw = run_cli(["send", f"{BASE}/users", "--raw"])
        self.assertEqual(raw.returncode, 0, raw.stderr)
        self.assertIn('{"users": [{"id": 1', raw.stdout)
        self.assertNotIn("\n  \"users\"", raw.stdout)

    def test_insecure_flag_is_accepted(self):
        d = self.send_json("-k", f"{BASE}/get")
        self.assertEqual(d["status"], 200)

    def test_negative_connection_refused(self):
        port = free_port()
        r = run_cli(["send", f"http://127.0.0.1:{port}/"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("ERROR", r.stderr)
        j = run_cli(["send", f"http://127.0.0.1:{port}/", "--json"])
        self.assertEqual(j.returncode, 2)
        self.assertFalse(json.loads(j.stdout)["ok"])

    def test_negative_timeout(self):
        start = time.time()
        r = run_cli(["send", f"{BASE}/slow?s=4", "--timeout", "1"], timeout=20)
        elapsed = time.time() - start
        self.assertEqual(r.returncode, 2)
        self.assertIn("ERROR", r.stderr)
        self.assertLess(elapsed, 3.5, "the request should have been cut off at the 1s timeout")

    def test_negative_undefined_variable(self):
        r = run_cli(["send", "{{missing}}/users"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("undefined variable: missing", r.stderr)

    def test_negative_bad_arguments(self):
        cases = [
            (["send"], "a URL is required"),
            (["send", "--method", "FETCH", f"{BASE}/get"], "unsupported HTTP method"),
            (["send", "--definitely-not-an-option", f"{BASE}/get"], "unknown option"),
            (["send", "--body-mode", "bogus", f"{BASE}/get"], "unknown body mode"),
            (["send", "--auth", "weird:x", f"{BASE}/get"], "unknown auth spec"),
            (["send", "--timeout", "0", f"{BASE}/get"], "timeout must be"),
            (["send", "-H", "malformed", f"{BASE}/get"], "invalid header"),
            (["send", "-q", "novalue", f"{BASE}/get"], "invalid query"),
            (["send", "ftp://x/y"], "unsupported scheme"),
        ]
        for args, needle in cases:
            r = run_cli(args)
            self.assertEqual(r.returncode, 2, f"{args}: {r.stdout} {r.stderr}")
            self.assertIn(needle, r.stderr, str(args))


class WorkspaceTest(unittest.TestCase):
    def test_env_and_collection_commands(self):
        ws = new_ws("ws_env")
        r = run_cli(["env", "set", "local", "baseUrl", BASE, "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(Path(ws).exists())
        r = run_cli(["env", "set", "local", "token", "s3cret", "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        r = run_cli(["env", "list", "--workspace", ws])
        self.assertIn("* local", r.stdout)
        self.assertIn(f"baseUrl = {BASE}", r.stdout)
        self.assertIn("token = s3cret", r.stdout)

        r = run_cli(["env", "use", "httpbin", "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        r = run_cli(["env", "list", "--workspace", ws, "--json"])
        envs = json.loads(r.stdout)
        self.assertFalse(next(e for e in envs if e["name"] == "local")["active"])
        self.assertTrue(next(e for e in envs if e["name"] == "httpbin")["active"])
        run_cli(["env", "use", "local", "--workspace", ws])

        r = run_cli(["collection", "list", "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Sample API (3 requests)", r.stdout)
        self.assertIn("List users", r.stdout)
        self.assertEqual(r.stdout.count("{{baseUrl}}"), 3)

        r = run_cli(["collection", "show", "Sample API", "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        col = json.loads(r.stdout)
        self.assertEqual(col["name"], "Sample API")
        self.assertEqual(len(col["requests"]), 3)
        self.assertEqual(col["requests"][1]["auth"]["type"], "bearer")

        # Run a saved request with {{baseUrl}} from the active environment.
        r = run_cli(["collection", "run", "Sample API/List users", "--workspace", ws, "--json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        self.assertEqual(d["status"], 200)
        body = json.loads(d["body"])
        self.assertEqual(body["total"], 2)
        self.assertEqual(body["users"][0]["name"], "Ada")
        self.assertEqual(len(body["users"]), 2)

        # The POST sample expands {{token}} in both body and bearer auth.
        r = run_cli(["collection", "run", "Sample API/Create user", "--workspace", ws, "--json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout)
        body = json.loads(d["body"])
        self.assertEqual(body["method"], "POST")
        self.assertEqual(body["auth"], "Bearer s3cret")
        self.assertEqual(json.loads(body["body"])["name"], "Ada Lovelace")
        self.assertEqual(body["headers"]["content-type"], "application/json")

    def test_explicit_env_override(self):
        ws = new_ws("ws_env_override")
        run_cli(["env", "set", "local", "baseUrl", BASE, "--workspace", ws])
        run_cli(["env", "set", "httpbin", "baseUrl", BASE, "--workspace", ws])
        r = run_cli(["send", "{{baseUrl}}/get", "--env", "httpbin", "--workspace", ws, "--json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(json.loads(r.stdout)["status"], 200)
        r = run_cli(["send", "{{baseUrl}}/get", "--env", "nope", "--workspace", ws])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown environment", r.stderr)
        r = run_cli(["send", "{{baseUrl}}/get", "--env", "local"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("no workspace found", r.stderr)

    def test_history_recorded_and_cleared(self):
        ws = new_ws("ws_hist")
        r = run_cli(["send", f"{BASE}/get", "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        r = run_cli(["send", f"{BASE}/users", "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        r = run_cli(["history", "list", "--workspace", ws, "--json"])
        hist = json.loads(r.stdout)
        self.assertEqual(len(hist), 2)
        self.assertEqual(hist[0]["url"], f"{BASE}/users")   # newest first
        self.assertEqual(hist[0]["status"], 200)
        self.assertEqual(hist[1]["url"], f"{BASE}/get")
        r = run_cli(["history", "list", "--workspace", ws])
        self.assertIn("GET", r.stdout)
        r = run_cli(["history", "clear", "--workspace", ws])
        self.assertEqual(r.returncode, 0, r.stderr)
        hist = json.loads(run_cli(["history", "list", "--workspace", ws, "--json"]).stdout)
        self.assertEqual(hist, [])

    def test_no_history_flag(self):
        ws = new_ws("ws_nohist")
        run_cli(["send", f"{BASE}/get", "--workspace", ws])
        run_cli(["send", f"{BASE}/get", "--workspace", ws, "--no-history"])
        hist = json.loads(run_cli(["history", "list", "--workspace", ws, "--json"]).stdout)
        self.assertEqual(len(hist), 1)

    def test_negative_collection_and_env_errors(self):
        ws = new_ws("ws_neg")
        run_cli(["env", "set", "local", "baseUrl", BASE, "--workspace", ws])
        r = run_cli(["collection", "run", "Sample API/No such request", "--workspace", ws])
        self.assertEqual(r.returncode, 2)
        self.assertIn("request not found", r.stderr)
        r = run_cli(["collection", "show", "Nope", "--workspace", ws])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown collection", r.stderr)
        r = run_cli(["collection", "run", "NoSlash", "--workspace", ws])
        self.assertEqual(r.returncode, 2)
        self.assertIn("<collection>/<request>", r.stderr)
        r = run_cli(["env", "use", "ghost", "--workspace", ws])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown environment", r.stderr)
        r = run_cli(["env", "set", "ghost", "k", "v", "--workspace", ws])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown environment", r.stderr)
        r = run_cli(["collection", "run", "Sample API/List users", "--workspace", str(Path(TMPROOT) / "missing.json")])
        self.assertEqual(r.returncode, 2)
        self.assertIn("no workspace", r.stderr)

    def test_negative_invalid_workspace_json(self):
        bad = Path(TMPROOT) / "broken.json"
        bad.write_text("this is not json")
        r = run_cli(["collection", "list", "--workspace", str(bad)])
        self.assertEqual(r.returncode, 2)
        self.assertIn("not valid JSON", r.stderr)

    def test_negative_missing_workspace_for_list(self):
        r = run_cli(["env", "list"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("no workspace", r.stderr)


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI tests run on macOS only")
class GuiTest(unittest.TestCase):
    def _ws(self, name):
        ws = new_ws(name)
        run_cli(["env", "set", "local", "baseUrl", BASE, "--workspace", ws])
        return ws

    def test_gui_screenshot_png(self):
        skip_if_locked(self)
        ws = self._ws("ws_gui_shot")
        shot = Path(TMPROOT) / "gui.png"
        r = run_cli(["gui", "--workspace", ws, "--shot", str(shot), "--run"], timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("shot:", r.stdout)
        self.assertTrue(shot.exists(), "screenshot file was not written")
        data = shot.read_bytes()
        self.assertTrue(data.startswith(b"\x89PNG\r\n\x1a\n"), "not a PNG file")
        self.assertGreater(len(data), 2000)
        width = int.from_bytes(data[16:20], "big")
        height = int.from_bytes(data[20:24], "big")
        self.assertEqual((width, height), (1280, 800))
        # The run wrote the request into history.
        hist = json.loads(run_cli(["history", "list", "--workspace", ws, "--json"]).stdout)
        self.assertEqual(len(hist), 1)
        self.assertEqual(hist[0]["url"], f"{BASE}/users")

    def test_gui_window_opens_with_title(self):
        skip_if_locked(self)
        ws = self._ws("ws_gui_window")
        proc = subprocess.Popen([str(BIN), "gui", "--workspace", ws],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV)
        title = ""
        try:
            for _ in range(40):
                time.sleep(0.25)
                script = ('tell application "System Events" to tell (first process whose unix id is '
                          f'{proc.pid}) to get name of window 1')
                r = subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
                if r.returncode == 0 and r.stdout.strip():
                    title = r.stdout.strip()
                    break
            self.assertIn("cpostman", title.lower(), f"window title was {title!r}")
            self.assertIsNone(proc.poll(), "cpostman gui exited early")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()

    def test_gui_negative_unknown_option(self):
        r = run_cli(["gui", "--bogus"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)


if __name__ == "__main__":
    unittest.main()
