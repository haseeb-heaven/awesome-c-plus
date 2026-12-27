"""End-to-end tests for retro-maze-3d — GameBoy-green first-person maze (32x32) with stamina, countdown and menu screens.

Runs the release binary headlessly (no window needed):
  * --selftest proves the deterministic game rules and renderer
  * --bench N times the software renderer and prints a JSON row
  * --shot writes a PPM frame (header + dimensions checked)
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "retro-maze-3d")
BIN = os.path.join(PROJ, "bin", "retro-maze-3d")
DIST = os.path.join(PROJ, "dist", "retro-maze-3d-macos-arm64")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "binary must exist after build.sh"


def run(args, timeout=120):
    ensure_built()
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout, cwd=ROOT)


class RetroMaze3DTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (16 checks)", r.stdout)
        passes = [l for l in r.stdout.splitlines() if l.startswith("PASS ")]
        self.assertEqual(len(passes), 16, r.stdout)
        self.assertNotIn("FAIL ", r.stdout)

    def test_bench_json_and_renderer_speed(self):
        r = run(["--bench", "120"])
        self.assertEqual(r.returncode, 0, r.stderr)
        row = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(row["frames"], 120)
        self.assertGreater(row["ms_per_frame"], 0.0)
        self.assertGreater(row["fps"], 60.0)
        self.assertNotEqual(row["hash"], "00000000")

    def test_bench_is_deterministic(self):
        a = json.loads(run(["--bench", "90"]).stdout.strip().splitlines()[-1])
        b = json.loads(run(["--bench", "90"]).stdout.strip().splitlines()[-1])
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a.get("score"), b.get("score"))
        self.assertEqual(a.get("steps"), b.get("steps"))

    def test_shot_writes_ppm_frame(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "frame.ppm")
            r = run(["--shot", out, "--frames", "30"])
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            payload = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertTrue(payload["ok"])
            data = open(out, "rb").read()
            self.assertEqual(data[:2], b"P6")
            header = data.split(b"\n", 3)
            self.assertEqual(header[1], b"640 480")
            self.assertEqual(header[2], b"255")
            self.assertEqual(len(header[3]), 640 * 480 * 3)
            self.assertGreater(len(set(header[3])), 8, "frame must contain real drawing")

    def test_help_mentions_modes(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("--selftest", r.stdout)
        self.assertIn("--bench", r.stdout)
        self.assertIn("--shot", r.stdout)

    def test_release_dist_binary(self):
        if sys.platform != "darwin":
            self.skipTest("dist/retro-maze-3d-macos-arm64 is the committed macOS release binary")
        if not os.path.exists(DIST):
            self.skipTest("dist binary is built on macOS arm64 only")
        self.assertTrue(os.access(DIST, os.X_OK), "dist binary must be executable")
        r = subprocess.run([DIST, "--selftest"], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main()
