"""End-to-end tests for cbrowser (C+ core + native AppKit/WKWebView engine).

Zero external network: the render/autotest suites run against a local HTTP
server on 127.0.0.1, plus a local self-signed HTTPS server for the TLS
interstitial when openssl is available.
"""
import base64
import http.server
import os
import shutil
import socketserver
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop
if sys.platform != "darwin":
    raise unittest.SkipTest("cbrowser is macOS-only (AppKit + WKWebView)")

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cbrowser"
BIN = PROJECT / "bin" / "cbrowser"
HOME_HTML = PROJECT / "samples" / "home.html"
GUIDE_HTML = PROJECT / "samples" / "guide.html"

PAGE1 = (b"<!doctype html><html><head><meta charset='utf-8'><title>Autotest Home</title></head>"
         b"<body><h1>Autotest Home</h1><p>Autotest body text for find in page. Autotest again.</p>"
         b"<a id='p2' href='/page2.html'>next</a></body></html>")
PAGE2 = (b"<!doctype html><html><head><meta charset='utf-8'><title>Autotest Page 2</title></head>"
         b"<body><h1>Page 2</h1></body></html>")
SLOW_TOTAL = 4_000_000


class LocalHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def _send(self, code, body=b"", ctype="text/html", extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if body:
            self.wfile.write(body)

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/page.html":
            self._send(200, PAGE1)
        elif path == "/page2.html":
            self._send(200, PAGE2)
        elif path == "/missing":
            self._send(404, b"<html><body>not found</body></html>")
        elif path == "/download":
            self._send(200, b"CBrowser download payload\n", "application/octet-stream",
                       {"Content-Disposition": 'attachment; filename="sample.txt"'})
        elif path == "/slow":
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Disposition", 'attachment; filename="slow.bin"')
            self.send_header("Content-Length", str(SLOW_TOTAL))
            self.end_headers()
            chunk = b"x" * 8192
            try:
                sent = 0
                while sent < SLOW_TOTAL:
                    self.wfile.write(chunk)
                    self.wfile.flush()
                    sent += len(chunk)
                    time.sleep(0.05)
            except Exception:
                pass
        elif path == "/auth":
            auth = self.headers.get("Authorization", "")
            if not auth.startswith("Basic "):
                self._send(401, b"authentication required", "text/plain",
                           {"WWW-Authenticate": 'Basic realm="cbrowser-test"'})
                return
            try:
                decoded = base64.b64decode(auth.split(" ", 1)[1]).decode()
            except Exception:
                decoded = ""
            if decoded == "test:secret":
                self._send(200, b"<html><head><title>Authenticated</title></head><body>welcome</body></html>")
            else:
                self._send(401, b"bad credentials", "text/plain",
                           {"WWW-Authenticate": 'Basic realm="cbrowser-test"'})
        elif path == "/tls-page":
            self._send(200, b"<html><head><title>TLS Page</title></head><body>secure</body></html>")
        else:
            self._send(404, b"<html><body>not found</body></html>")


class ThreadedServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def start_http_server():
    srv = ThreadedServer(("127.0.0.1", 0), LocalHandler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


def start_tls_server(tmpdir):
    openssl = shutil.which("openssl")
    if openssl is None:
        return None, None
    cert = Path(tmpdir) / "cert.pem"
    key = Path(tmpdir) / "key.pem"
    res = subprocess.run(
        [openssl, "req", "-x509", "-newkey", "rsa:2048", "-keyout", str(key), "-out", str(cert),
         "-days", "2", "-nodes", "-subj", "/CN=localhost"],
        capture_output=True, text=True)
    if res.returncode != 0:
        return None, None
    srv = ThreadedServer(("127.0.0.1", 0), LocalHandler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(str(cert), str(key))
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, srv.server_address[1]


def winid_for(name):
    helper = Path.home() / ".capy" / "work" / "tools" / "winid"
    if helper.exists():
        r = subprocess.run([str(helper), name], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            try:
                return int(r.stdout.splitlines()[0].split()[0])
            except (ValueError, IndexError):
                pass
    r = subprocess.run(
        ["osascript", "-e", f'tell application "System Events" to tell process "{name}" to count windows'],
        capture_output=True, text=True)
    try:
        return 1 if int(r.stdout.strip()) > 0 else None
    except (ValueError, TypeError):
        return None


def setUpModule():
    if os.environ.get("CBROWSER_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def proc_cpu(pid):
    r = subprocess.run(["ps", "-o", "%cpu=", "-p", str(pid)], capture_output=True, text=True)
    try:
        return float(r.stdout.strip())
    except ValueError:
        return None


def run_cli(*args, timeout=40):
    return subprocess.run([str(BIN), *args], capture_output=True, text=True, timeout=timeout)


class CBrowserCoreTest(unittest.TestCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 10_000)
        dist = ROOT / "apps" / "cbrowser" / "dist" / "cbrowser-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")

    def test_selftest(self):
        r = run_cli("--selftest")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS", r.stdout)
        # core selftest covers URL rules, start page, bookmarks, zoom, settings, history, session, downloads
        self.assertGreaterEqual(int(r.stdout.split("cbrowser selftest:")[1].split("/")[0].strip()), 35)

    def test_normalize_cli(self):
        cases = {
            "example.com": "https://example.com",
            "https://example.com/a?b=1": "https://example.com/a?b=1",
            "c plus browser": "https://duckduckgo.com/?q=c+plus+browser",
            "about:blank": "about:blank",
            "localhost:8080": "http://localhost:8080",
            "127.0.0.1:9000/x": "http://127.0.0.1:9000/x",
            "/tmp/a.html": "file:///tmp/a.html",
        }
        for given, expect in cases.items():
            r = run_cli("--normalize", given)
            self.assertEqual(r.returncode, 0, given)
            self.assertEqual(r.stdout.strip(), expect, given)

    def test_normalize_uses_search_engine_setting(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(run_cli("--state-dir", d, "--settings-set", "search_engine", "google").returncode, 0)
            r = run_cli("--state-dir", d, "--normalize", "c plus browser")
            self.assertEqual(r.stdout.strip(), "https://www.google.com/search?q=c+plus+browser")
            self.assertEqual(run_cli("--state-dir", d, "--settings-set", "search_engine", "bing").returncode, 0)
            r = run_cli("--state-dir", d, "--normalize", "c plus browser")
            self.assertEqual(r.stdout.strip(), "https://www.bing.com/search?q=c+plus+browser")

    def test_startpage_html(self):
        r = run_cli("--dump-startpage")
        self.assertEqual(r.returncode, 0)
        for needle in ["<title>CBrowser</title>", "haseeb-heaven/awesome-c-plus", "private window",
                       "downloads", "history", "&#8984;F"]:
            self.assertIn(needle, r.stdout)
        self.assertGreater(len(r.stdout), 500)

    def test_version(self):
        r = run_cli("--version")
        self.assertIn("cbrowser 4.0.0", r.stdout)

    def test_help_lists_new_stores(self):
        r = run_cli("--help")
        for flag in ["--history-add", "--settings-set", "--session-save", "--downloads-list", "--private", "--no-restore"]:
            self.assertIn(flag, r.stdout)

    def test_bookmarks_json_persistence(self):
        with tempfile.TemporaryDirectory() as d:
            def run(*args):
                return run_cli("--state-dir", d, *args)
            self.assertEqual(run("--bookmark-add", "https://example.com", "Example").returncode, 0)
            self.assertEqual(run("--bookmark-add", "https://cplus.dev", "C+ language").returncode, 0)
            listed = run("--list-bookmarks")
            self.assertEqual(listed.returncode, 0)
            self.assertIn("Example\thttps://example.com", listed.stdout)
            self.assertIn("C+ language\thttps://cplus.dev", listed.stdout)
            data = (Path(d) / "bookmarks.json").read_text()
            self.assertIn('"title": "Example"', data)
            self.assertIn('"url": "https://cplus.dev"', data)
            self.assertEqual(run("--bookmark-remove", "https://example.com").returncode, 0)
            listed = run("--list-bookmarks")
            self.assertNotIn("example.com", listed.stdout)
            self.assertIn("https://cplus.dev", listed.stdout)
            self.assertEqual(run("--bookmark-toggle", "https://example.com", "Example").returncode, 0)
            self.assertIn("example.com", run("--list-bookmarks").stdout)

    def test_zoom_persistence_per_site(self):
        with tempfile.TemporaryDirectory() as d:
            def run(*args):
                return run_cli("--state-dir", d, *args)
            self.assertEqual(run("--zoom-get", "https://example.com/page").stdout.strip(), "100")
            self.assertEqual(run("--zoom-set", "https://example.com/page", "150").stdout.strip(), "150")
            self.assertEqual(run("--zoom-get", "https://example.com/other").stdout.strip(), "150")
            self.assertEqual(run("--zoom-get", "https://cplus.dev/").stdout.strip(), "100")
            self.assertEqual(run("--zoom-set", "https://example.com/", "999").stdout.strip(), "300")
            self.assertIn("example.com", (Path(d) / "zoom.json").read_text())

    def test_settings_persistence(self):
        with tempfile.TemporaryDirectory() as d:
            def run(*args):
                return run_cli("--state-dir", d, *args)
            self.assertNotEqual(run("--settings-get", "homepage").returncode, 0)
            self.assertEqual(run("--settings-set", "homepage", "https://example.com/start").returncode, 0)
            self.assertEqual(run("--settings-set", "search_engine", "brave").returncode, 0)
            self.assertEqual(run("--settings-set", "restore_session", "0").returncode, 0)
            self.assertEqual(run("--settings-get", "homepage").stdout.strip(), "https://example.com/start")
            self.assertEqual(run("--settings-get", "search_engine").stdout.strip(), "brave")
            self.assertEqual(run("--settings-get", "restore_session").stdout.strip(), "0")
            self.assertIn("settings", run("--dump-settings").stdout)

    def test_history_store_cli(self):
        with tempfile.TemporaryDirectory() as d:
            def run(*args):
                return run_cli("--state-dir", d, *args)
            self.assertEqual(run("--history-add", "https://a.dev", "Alpha Site").returncode, 0)
            self.assertEqual(run("--history-add", "https://b.dev", "Beta Site").returncode, 0)
            listed = run("--list-history").stdout
            self.assertIn("Beta Site\thttps://b.dev", listed)
            self.assertIn("Alpha Site\thttps://a.dev", listed)
            self.assertLess(listed.index("b.dev"), listed.index("a.dev"))
            # de-dupe moves existing URL back to the front
            self.assertEqual(run("--history-add", "https://a.dev", "Alpha Site").returncode, 0)
            listed = run("--list-history").stdout
            self.assertLess(listed.index("a.dev"), listed.index("b.dev"))
            self.assertEqual(run("--search-history", "Beta").stdout.strip(), "Beta Site\thttps://b.dev")
            self.assertEqual(run("--history-add", "about:blank").returncode, 1)
            self.assertEqual(run("--history-remove", "https://b.dev").returncode, 0)
            self.assertNotIn("b.dev", run("--list-history").stdout)
            self.assertEqual(run("--clear-history").returncode, 0)
            self.assertEqual(run("--list-history").stdout.strip(), "")

    def test_session_store_cli(self):
        with tempfile.TemporaryDirectory() as d:
            def run(*args):
                return run_cli("--state-dir", d, *args)
            self.assertEqual(run("--session-save", "https://a.dev/one", "https://b.dev/two").returncode, 0)
            dump = run("--session-dump").stdout
            self.assertIn("active=0", dump)
            self.assertIn("https://a.dev/one", dump)
            self.assertIn("https://b.dev/two", dump)
            self.assertIn("session.json", [p.name for p in Path(d).iterdir()])
            self.assertEqual(run("--session-clear").returncode, 0)
            self.assertEqual(run("--session-dump").stdout.strip(), "active=0")

    def test_engine_check_and_headless_webkit_render(self):
        r = run_cli("--engine-check")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("webkit: available", r.stdout)
        r = run_cli("--render", HOME_HTML.as_uri(), timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Rendered by WebKit in a C+ app", r.stdout)
        self.assertIn("WKWebView engine", r.stdout)

    def test_render_http_error(self):
        srv, port = start_http_server()
        try:
            r = run_cli("--render", f"http://127.0.0.1:{port}/missing", timeout=60)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("HTTP 404", r.stderr)
            r = run_cli("--render", f"http://127.0.0.1:{port}/page.html", timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("Autotest Home", r.stdout)
        finally:
            srv.shutdown()

    def test_autotest_end_to_end(self):
        tmpdir = tempfile.mkdtemp(prefix="cbrowser-autotest-")
        state = Path(tmpdir) / "state"
        dl = Path(tmpdir) / "downloads"
        env = dict(os.environ, CBROWSER_AUTOTEST_FILE_URL=HOME_HTML.as_uri())
        srv, port = start_http_server()
        tls_srv, tls_port = start_tls_server(tmpdir)
        try:
            self.assertEqual(run_cli("--state-dir", str(state), "--settings-set", "download_dir", str(dl)).returncode, 0)
            args = ["--state-dir", str(state), "--engine-autotest", f"http://127.0.0.1:{port}"]
            if tls_port:
                args += ["--autotest-tls", f"https://127.0.0.1:{tls_port}/tls-page"]
            r = subprocess.run([str(BIN), *args], capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + "\n" + r.stderr)
            self.assertIn("AUTOTEST PASS", r.stdout)
            expected = [
                "window: created and visible",
                "window: WKWebView attached to the window",
                "navigation: page title",
                "navigation: back",
                "navigation: forward",
                "JS alert/confirm/prompt answers",
                "WKUIDelegate dialogs fired",
                "window.open opened a new tab",
                "tabs: switch",
                "tabs: close",
                "tabs: reopen closed tab restores URL",
                "history: visit recorded in C+ store",
                "HTTP 404 detected from response",
                "HTTP error page shown",
                "download: file written to disk",
                "download: file content intact",
                "download: ledger persisted in C+ store",
                "download: cancel sets cancelled state",
                "download: cancellation persisted in ledger",
                "private: browsing does not add history",
                "session: open tabs saved",
                "find: match found in page",
                "zoom: in to 110%",
                "zoom: persisted per site",
                "HTTP basic auth challenge completes",
                "address bar: loads local file URL",
            ]
            if tls_port:
                expected += [
                    "TLS: untrusted certificate shows interstitial",
                    "TLS: interstitial title set",
                    "TLS: proceed opens the page after user override",
                ]
            for name in expected:
                self.assertIn(f"PASS {name}", r.stdout, f"missing PASS for {name}:\n{r.stdout}")
            self.assertNotIn("FAIL", r.stdout)
            # real download file written through WKDownload
            self.assertEqual((dl / "sample.txt").read_text(), "CBrowser download payload\n")
            ledgers = (state / "downloads.json").read_text()
            self.assertIn("completed", ledgers)
            self.assertIn("cancelled", ledgers)
            self.assertTrue((state / "history.json").exists())
            self.assertTrue((state / "session.json").exists())
            self.assertTrue((state / "zoom.json").exists())
        finally:
            srv.shutdown()
            if tls_srv is not None:
                tls_srv.shutdown()
            shutil.rmtree(tmpdir, ignore_errors=True)

    def test_session_restore_autotest(self):
        tmpdir = tempfile.mkdtemp(prefix="cbrowser-restore-")
        state = Path(tmpdir) / "state"
        srv, port = start_http_server()
        try:
            base = f"http://127.0.0.1:{port}"
            self.assertEqual(run_cli("--state-dir", str(state), "--session-save",
                                     f"{base}/page.html", f"{base}/page2.html").returncode, 0)
            r = subprocess.run([str(BIN), "--state-dir", str(state), "--engine-autotest-restore"],
                               capture_output=True, text=True, timeout=40)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("AUTOTEST PASS", r.stdout)
            self.assertIn("PASS restore: all saved tabs reopened", r.stdout)
            self.assertIn("PASS restore: tab URL restored", r.stdout)
            self.assertNotIn("FAIL", r.stdout)
        finally:
            srv.shutdown()
            shutil.rmtree(tmpdir, ignore_errors=True)


@unittest.skipUnless(sys.platform == "darwin", "AppKit GUI test runs on macOS only")
class CBrowserGuiTest(unittest.TestCase):
    def test_launch_loads_local_page_and_idles(self):
        skip_if_locked(self)
        # Window creation and WebKit rendering are asserted in-process by
        # --engine-autotest; this smoke test checks the real app process stays
        # up at idle after loading a local page.
        tmp = tempfile.mkdtemp(prefix="cbrowser-gui-")
        proc = subprocess.Popen([str(BIN), "--state-dir", tmp, "--no-restore", HOME_HTML.as_uri()],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            time.sleep(3.5)
            self.assertIsNone(proc.poll(), "cbrowser exited early")
            c1 = proc_cpu(proc.pid)
            time.sleep(2.0)
            c2 = proc_cpu(proc.pid)
            self.assertIsNone(proc.poll(), "cbrowser exited early")
            if c2 is not None:
                self.assertLess(c2, 5.0, f"idle CPU too high: {c2}%")
            self.assertIsNotNone(c1)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            time.sleep(0.4)
            subprocess.run(["pkill", "-x", "cbrowser"], capture_output=True)
            shutil.rmtree(tmp, ignore_errors=True)

    def test_private_window_launch(self):
        skip_if_locked(self)
        tmp = tempfile.mkdtemp(prefix="cbrowser-priv-")
        proc = subprocess.Popen([str(BIN), "--state-dir", tmp, "--private", "--no-restore", HOME_HTML.as_uri()],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.time() + 15
            alive = False
            while time.time() < deadline:
                time.sleep(0.25)
                if proc.poll() is not None:
                    break
                if time.time() > deadline - 12.5:
                    alive = True
                    break
            self.assertTrue(alive and proc.poll() is None, "private window process did not stay up")
            self.assertFalse((Path(tmp) / "history.json").exists(),
                             "private window must not create a history store")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            time.sleep(0.3)
            subprocess.run(["pkill", "-x", "cbrowser"], capture_output=True)
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
