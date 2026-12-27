import json
import os
import re
import shutil
import subprocess
import tempfile
import sys
import time
import unittest
from pathlib import Path
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "sewing-pattern"
BIN = PROJECT / "bin" / "sewing-pattern"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"


def winid_for(name):
    if not WINID.exists():
        return None
    r = subprocess.run([str(WINID), name], capture_output=True, text=True)
    if r.returncode != 0 or not r.stdout.strip():
        return None
    return r.stdout.splitlines()[0].split()[0]


def parse_kv(text):
    out = {}
    for tok in text.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def setUpModule():
    if os.environ.get("SEWING_SKIP_BUILD") == "1" and BIN.exists():
        return
    if shutil.which("clang") is None:
        raise unittest.SkipTest("clang not available")
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


class SewingHeadlessTest(unittest.TestCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists())
        self.assertGreater(BIN.stat().st_size, 10_000)
        dist = ROOT / "apps" / "sewing-pattern" / "dist" / "sewing-pattern-macos-arm64"
        self.assertTrue(dist.exists(), f"missing {dist}")

    def test_selftest(self):
        r = subprocess.run([str(BIN), "--selftest"], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 10/10", r.stdout)
        self.assertIn("particles=384 constraints=1418", r.stdout)

    def test_steps_stats(self):
        r0 = subprocess.run([str(BIN), "--steps", "0"], capture_output=True, text=True)
        self.assertEqual(r0.returncode, 0)
        kv0 = parse_kv(r0.stdout)
        self.assertEqual(kv0["steps"], "0")
        self.assertEqual(kv0["particles"], "384")
        self.assertEqual(kv0["constraints"], "1418")
        self.assertAlmostEqual(float(kv0["max_stretch"]), 1.0, places=3)
        self.assertEqual(float(kv0["energy"]), 0.0)
        self.assertNotEqual(kv0["checksum"], "0")

        r = subprocess.run([str(BIN), "--steps", "240"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        kv = parse_kv(r.stdout)
        self.assertEqual(kv["steps"], "240")
        self.assertGreater(float(kv["max_stretch"]), 1.0)
        self.assertLess(float(kv["max_stretch"]), 1.2)
        self.assertLess(float(kv["avg_stretch"]), 0.05)
        self.assertNotEqual(kv["checksum"], kv0["checksum"])

    def test_deterministic(self):
        a = parse_kv(subprocess.run([str(BIN), "--steps", "90"], capture_output=True, text=True).stdout)
        b = parse_kv(subprocess.run([str(BIN), "--steps", "90"], capture_output=True, text=True).stdout)
        self.assertEqual(a["checksum"], b["checksum"])
        self.assertEqual(a["max_stretch"], b["max_stretch"])

    def test_export_svg_and_json(self):
        svg = Path("/tmp") / f"sew_test_{os.getpid()}.svg"
        js = Path("/tmp") / f"sew_test_{os.getpid()}.json"
        try:
            r = subprocess.run([str(BIN), "--steps", "120", "--export-svg", str(svg), "--export-json", str(js)],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("svg=" + str(svg) + " ok", r.stdout)
            self.assertIn("json=" + str(js) + " ok", r.stdout)
            svg_text = svg.read_text()
            self.assertIn("<svg", svg_text)
            self.assertIn("</svg>", svg_text)
            self.assertIn("<polyline", svg_text)
            self.assertIn("<circle", svg_text)
            self.assertIn("sewing-pattern 24x16", svg_text)
            data = json.loads(js.read_text())
            self.assertEqual(data["meta"]["cols"], 24)
            self.assertEqual(data["meta"]["rows"], 16)
            self.assertEqual(data["meta"]["steps"], 120)
            self.assertEqual(len(data["particles"]), 384)
            self.assertEqual(len(data["constraints"]), 1418)
            self.assertEqual(len(data["handles"]), 3)
            pinned = [p for p in data["particles"] if p[2] == 1]
            self.assertEqual(len(pinned), 3)
            for p in data["particles"]:
                self.assertTrue(0 <= p[0] <= 3000)
                self.assertTrue(0 <= p[1] <= 3000)
        finally:
            svg.unlink(missing_ok=True)
            js.unlink(missing_ok=True)

    def test_custom_mesh_size(self):
        r = subprocess.run([str(BIN), "--steps", "10", "--cols", "8", "--rows", "6"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        kv = parse_kv(r.stdout)
        self.assertEqual(kv["particles"], "48")
        # horizontal 7*6 + vertical 8*5 + shear 2*7*5 = 42 + 40 + 70 = 152
        self.assertEqual(kv["constraints"], "152")

    def test_bench(self):
        r = subprocess.run([str(BIN), "--bench", "3000"], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr)
        kv = parse_kv(r.stdout)
        self.assertEqual(kv["steps"], "3000")
        self.assertGreater(float(kv["steps_per_sec"]), 500.0)
        self.assertGreater(float(kv["us_per_step"]), 0.0)
        self.assertLess(float(kv["max_stretch"]), 1.2)

    def test_version(self):
        r = subprocess.run([str(BIN), "--version"], capture_output=True, text=True)
        self.assertIn("sewing-pattern", r.stdout)


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI test runs on macOS only")
class SewingGuiTest(unittest.TestCase):
    def test_window_runs_and_exports(self):
        skip_if_locked(self)
        if not WINID.exists():
            self.skipTest("requires the winid helper (Accessibility window lookup)")
        out_dir = Path.home() / "sewing-pattern-out"
        svg = out_dir / "sewing-pattern.svg"
        js = out_dir / "sewing-pattern.json"
        for p in (svg, js):
            p.unlink(missing_ok=True)
        proc = subprocess.Popen([str(BIN), "--warm", "60"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            wid = None
            for _ in range(60):
                time.sleep(0.2)
                wid = winid_for("sewing-pattern")
                if wid:
                    break
            self.assertIsNotNone(wid, "sewing-pattern window never appeared")
            time.sleep(0.6)
            script = (
                'tell application "System Events" to tell (first process whose unix id is '
                f'{proc.pid}) to set frontmost to true'
            )

            def activate():
                # Focus can be stolen while the suite runs under load, so re-activate
                # before every keystroke.
                subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
                time.sleep(0.3)

            activate()
            # G = gust, S = export SVG + JSON. The app is launched with --warm 60,
            # so a reload under load can export at exactly step 60; press S again
            # until the simulator has advanced past the warm-up steps.
            subprocess.run(["osascript", "-e", 'tell application "System Events" to keystroke "g"'],
                           capture_output=True, text=True)
            time.sleep(0.4)
            data = None
            exported = False
            for _ in range(10):
                for p in (svg, js):
                    p.unlink(missing_ok=True)
                activate()
                subprocess.run(["osascript", "-e", 'tell application "System Events" to keystroke "s"'],
                               capture_output=True, text=True)
                for _ in range(20):
                    time.sleep(0.2)
                    if svg.exists() and js.exists():
                        exported = True
                        break
                if exported:
                    data = json.loads(js.read_text())
                    if data["meta"]["steps"] > 60:
                        break
                time.sleep(0.5)
            self.assertTrue(exported, "pressing S did not export sewing-pattern.svg/.json")
            self.assertIn("<svg", svg.read_text()[:500])
            self.assertGreater(data["meta"]["steps"], 60)
            self.assertEqual(len(data["particles"]), 384)
            self.assertIsNone(proc.poll(), "sewing-pattern exited early")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            for p in (svg, js):
                p.unlink(missing_ok=True)
            try:
                out_dir.rmdir()
            except OSError:
                pass


class PatternFileTest(unittest.TestCase):
    """Clothing3D pattern.json reading, measurement and SVG rendering."""

    def test_pattern_stats(self):
        pat = PROJECT / "samples" / "bodice.json"
        r = subprocess.run([str(BIN), "--pattern", str(pat)], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("pieces=2", r.stdout)
        self.assertIn("piece Front bodice closed=1 points=8", r.stdout)
        self.assertRegex(r.stdout, r"perimeter=\d+\.\d")
        self.assertIn("piece Sleeve closed=0", r.stdout)

    def test_pattern_svg_and_gui(self):
        skip_if_locked(self)
        pat = PROJECT / "samples" / "bodice.json"
        out = Path(tempfile.mkdtemp()) / "pattern.svg"
        r = subprocess.run([str(BIN), "--pattern-svg", str(pat), str(out)], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue(out.exists())
        svg = out.read_text()
        self.assertIn("<svg", svg)
        self.assertIn("<polygon", svg)

    def test_pattern_missing_file_fails(self):
        r = subprocess.run([str(BIN), "--pattern", "/no/such/pattern.json"], capture_output=True, text=True, timeout=30)
        self.assertNotEqual(r.returncode, 0)


if __name__ == "__main__":
    unittest.main()
