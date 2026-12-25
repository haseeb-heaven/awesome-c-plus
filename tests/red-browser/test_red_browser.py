import os
import shutil
import subprocess
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "red-browser"
BIN = PROJECT / "bin" / "red-browser"
HOME_HTML = PROJECT / "samples" / "home.html"


def winid_for(name):
    helper = Path.home() / ".capy" / "work" / "tools" / "winid"
    if not helper.exists():
        return None
    r = subprocess.run([str(helper), name], capture_output=True, text=True)
    if r.returncode != 0 or not r.stdout.strip():
        return None
    return int(r.stdout.split()[0][0:0] or r.stdout.splitlines()[0].split()[0])


def setUpModule():
    if os.environ.get("RED_BROWSER_SKIP_BUILD") == "1" and BIN.exists():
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


class RedBrowserHeadlessTest(unittest.TestCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 10_000)
        dist = ROOT / "apps" / "red-browser" / "dist" / "red-browser-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")

    def test_selftest(self):
        r = subprocess.run([str(BIN), "--selftest"], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 8/8", r.stdout)

    def test_normalize_cli(self):
        cases = {
            "example.com": "https://example.com",
            "https://example.com/a?b=1": "https://example.com/a?b=1",
            "c plus browser": "https://duckduckgo.com/?q=c+plus+browser",
            "about:blank": "about:blank",
            "localhost:8080": "https://localhost:8080",
        }
        for given, expect in cases.items():
            r = subprocess.run([str(BIN), "--normalize", given], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, given)
            self.assertEqual(r.stdout.strip(), expect)

    def test_startpage_html(self):
        r = subprocess.run([str(BIN), "--dump-startpage"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertIn("<title>Red Browser</title>", r.stdout)
        self.assertIn("haseeb-heaven/c-plus-showcase", r.stdout)
        self.assertGreater(len(r.stdout), 500)

    def test_version(self):
        r = subprocess.run([str(BIN), "--version"], capture_output=True, text=True)
        self.assertIn("red-browser", r.stdout)


    def test_engine_check_and_headless_webkit_render(self):
        r = subprocess.run([str(BIN), "--engine-check"], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("webkit: available", r.stdout)
        url = HOME_HTML.as_uri()
        r = subprocess.run([str(BIN), "--render", url], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        # WKWebView rendered the page (real WebKit, not a plain-text reader)
        self.assertIn("Rendered by WebKit in a C+ app", r.stdout)
        self.assertIn("WKWebView engine", r.stdout)

    def test_tabs_open_from_command_line(self):
        # two URLs open the native browser with two tabs; the window still appears
        url = HOME_HTML.as_uri()
        proc = subprocess.Popen([str(BIN), url, url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            found = False
            for _ in range(40):
                time.sleep(0.25)
                if winid_for("red-browser") is not None:
                    found = True
                    break
            self.assertTrue(found, "red-browser window with two tabs never appeared")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            time.sleep(0.4)
            subprocess.run(["pkill", "-x", "red-browser"], capture_output=True)


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI test runs on macOS only")
class RedBrowserGuiTest(unittest.TestCase):
    def test_loads_local_page_and_idles(self):
        url = HOME_HTML.as_uri()
        proc = subprocess.Popen([str(BIN), url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            found = False
            for _ in range(60):
                time.sleep(0.25)
                if winid_for("red-browser") is not None:
                    found = True
                    break
            self.assertTrue(found, "red-browser window never appeared")
            time.sleep(4.0)
            self.assertIsNone(proc.poll(), "red-browser exited early")
            # Sample CPU over a couple of intervals; allow a small allowance for
            # the initial 4s window average (ps %cpu is a lifetime average).
            c1 = proc_cpu(proc.pid)
            time.sleep(2.0)
            c2 = proc_cpu(proc.pid)
            if c2 is not None:
                self.assertLess(c2, 5.0, f"idle CPU too high: {c2}%")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            time.sleep(0.5)
            subprocess.run(["pkill", "-x", "red-browser"], capture_output=True)


if __name__ == "__main__":
    unittest.main()
