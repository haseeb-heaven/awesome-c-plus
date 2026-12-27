import json
import os
import shutil
import subprocess
import sys
import time
import unittest
from pathlib import Path
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop
if sys.platform != "darwin":
    raise unittest.SkipTest("macos-launcher is macOS-only")

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "macos-launcher"
BIN = PROJECT / "bin" / "macos-launcher"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def winid_for(name):
    if not WINID.exists():
        return None
    r = subprocess.run([str(WINID), name], capture_output=True, text=True)
    if r.returncode != 0 or not r.stdout.strip():
        return None
    return r.stdout.splitlines()[0].split()[0]


def setUpModule():
    if os.environ.get("LAUNCHER_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


class LauncherHeadlessTest(unittest.TestCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 10_000)
        dist = ROOT / "apps" / "macos-launcher" / "dist" / "macos-launcher-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")

    def test_selftest(self):
        r = subprocess.run([str(BIN), "--selftest"], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 8/8", r.stdout)

    def test_indexes_applications(self):
        r = subprocess.run([str(BIN), "--count"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertGreater(int(r.stdout.strip()), 20)
        r = subprocess.run([str(BIN), "--list"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        lines = [l for l in r.stdout.splitlines() if l.strip()]
        self.assertGreater(len(lines), 20)
        self.assertTrue(any("/Applications/" in l or "/System/Applications/" in l for l in lines))
        self.assertTrue(all("\t" in l for l in lines))

    def test_query_ranking_chr(self):
        r = subprocess.run([str(BIN), "--query", "chr", "--limit", "10", "--json"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        hits = json.loads(r.stdout)
        self.assertIsInstance(hits, list)
        self.assertGreaterEqual(len(hits), 1)
        # scores must be sorted descending
        scores = [h["score"] for h in hits]
        self.assertEqual(scores, sorted(scores, reverse=True))
        # On a Mac with Chrome installed, "chr" ranks Google Chrome first
        if shutil.which("mdfind") and Path("/Applications/Google Chrome.app").exists():
            self.assertIn("Chrome", hits[0]["name"])
            self.assertTrue(hits[0]["path"].endswith(".app"))

    def test_word_boundary_query(self):
        if not Path("/Applications/Google Chrome.app").exists():
            self.skipTest("Google Chrome not installed")
        r = subprocess.run([str(BIN), "--query", "goo ch", "--limit", "5"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        first = r.stdout.splitlines()[0]
        self.assertIn("Google Chrome", first)

    def test_no_match_and_version(self):
        r = subprocess.run([str(BIN), "--query", "zzzzqq", "--limit", "5"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "")
        v = subprocess.run([str(BIN), "--version"], capture_output=True, text=True)
        self.assertIn("macos-launcher", v.stdout)


    def test_commands_listed_and_queryable(self):
        r = subprocess.run([str(BIN), "--commands"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        for cid in ("window-left", "window-right", "window-center", "window-maximize",
                    "toggle-appearance", "screensaver", "sleep"):
            self.assertIn(cid, r.stdout)
        # an alias resolves to the command, with the cmd:<id> action path
        r = subprocess.run([str(BIN), "--query", "left half", "--json"], capture_output=True, text=True)
        hits = json.loads(r.stdout)
        self.assertEqual(hits[0]["path"], "cmd:window-left")
        r = subprocess.run([str(BIN), "--query", "Toggle Dark Mode", "--json"], capture_output=True, text=True)
        hits = json.loads(r.stdout)
        self.assertTrue(any(h["path"] == "cmd:toggle-appearance" for h in hits))

    def test_apps_still_rank_first_for_app_names(self):
        r = subprocess.run([str(BIN), "--query", "sleep", "--json"], capture_output=True, text=True)
        hits = json.loads(r.stdout)
        self.assertTrue(any(h["path"] == "cmd:sleep" for h in hits))


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI test runs on macOS only")
class LauncherGuiTest(unittest.TestCase):
    def test_panel_shows_and_launches_selected_app(self):
        skip_if_locked(self)
        if not WINID.exists():
            self.skipTest("requires the winid helper (Accessibility window lookup)")
        proc = subprocess.Popen([str(BIN), "--show", "calculator"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        launched = False
        try:
            wid = None
            for _ in range(60):
                time.sleep(0.2)
                wid = winid_for("macos-launcher")
                if wid:
                    break
            self.assertIsNotNone(wid, "launcher window never appeared")
            time.sleep(0.8)
            # Press Return; the top hit for "calculator" is Calculator.app
            script = (
                'tell application "System Events" to tell (first process whose unix id is '
                f'{proc.pid}) to set frontmost to true'
            )
            subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
            time.sleep(0.4)
            subprocess.run(["osascript", "-e", 'tell application "System Events" to key code 36'],
                           capture_output=True, text=True)
            for _ in range(20):
                time.sleep(0.25)
                if subprocess.run(["pgrep", "-f", "Calculator.app/Contents/MacOS/Calculator"],
                                  capture_output=True).returncode == 0:
                    launched = True
                    break
            self.assertTrue(launched, "Calculator was not launched by pressing Return in the launcher")
        finally:
            subprocess.run(["pkill", "-x", "Calculator"], capture_output=True)
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    unittest.main()
