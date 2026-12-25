"""End-to-end tests for doom-cplus (raycaster).

Builds the binary with build.sh (if not already built) and drives the real
executable: --selftest, deterministic --frames runs, PPM frame dump, --bench.
Run: python3 -m unittest discover -s tests/doom-cplus -v
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games-3d", "doom-cplus")
BIN = os.path.join(PROJ, "bin", "doom-cplus")


def run(args, timeout=60):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN), "doom-cplus binary missing after build"


class DoomCplusTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED", r.stdout)
        self.assertIn("PASS collision", r.stdout)
        self.assertIn("PASS shooting", r.stdout)
        self.assertIn("PASS determinism", r.stdout)

    def test_frames_report_json(self):
        r = run(["--frames", "120"])
        self.assertEqual(r.returncode, 0, r.stderr)
        d = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(d["mode"], "frames")
        self.assertEqual(d["frames"], 120)
        self.assertEqual(d["alive"] + d["kills"], 12)
        self.assertGreater(d["shots"], 0)
        self.assertLessEqual(d["ammo"] + d["shots"], 48 + 1)
        self.assertGreater(d["hp"], 0)
        self.assertNotEqual(d["hash"], "00000000")

    def test_frames_deterministic(self):
        a = json.loads(run(["--frames", "240"]).stdout.strip().splitlines()[-1])
        b = json.loads(run(["--frames", "240"]).stdout.strip().splitlines()[-1])
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a["x"], b["x"])
        self.assertEqual(a["y"], b["y"])
        self.assertEqual(a["kills"], b["kills"])
        c = json.loads(run(["--frames", "300"]).stdout.strip().splitlines()[-1])
        self.assertNotEqual(a["hash"], c["hash"])

    def test_bot_makes_progress(self):
        d = json.loads(run(["--frames", "900"]).stdout.strip().splitlines()[-1])
        self.assertGreaterEqual(d["hits"], 1)
        self.assertGreater(d["x"], 2.5)  # bot walked forward from spawn

    def test_ppm_dump(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "frame.ppm")
            r = run(["--frames", "30", "--ppm", out])
            self.assertEqual(r.returncode, 0, r.stderr)
            data = open(out, "rb").read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertEqual(len(data), len(b"P6\n960 600\n255\n") + 960 * 600 * 3)
            body = data[len(b"P6\n960 600\n255\n"):]
            self.assertGreater(len(set(body[::97])), 20, "frame should not be a flat colour")

    def test_bench_output(self):
        d = json.loads(run(["--bench", "120"]).stdout.strip().splitlines()[-1])
        self.assertEqual(d["mode"], "bench")
        self.assertEqual(d["frames"], 120)
        self.assertGreater(d["fps"], 30.0)
        self.assertGreater(d["ms_per_frame"], 0.0)

    def test_window_stage_uses_sdl3(self):
        """The window/input layer is the Modern C+ SDL3 Stage class, not an AppKit shim."""
        src_dir = os.path.join(PROJ, "src")
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.m")))
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.h")))
        self.assertTrue(os.path.exists(os.path.join(src_dir, "stage.hp")))
        src = open(os.path.join(src_dir, "main.cp")).read()
        self.assertIn('#include "stage.hp"', src)
        self.assertNotIn("mac_window", src)
        self.assertIn("Stage ui = Stage(", src)

    def test_windowed_mode_dummy_video(self):
        """Exercise the SDL3 Stage present/input loop headlessly with the dummy video driver."""
        with tempfile.TemporaryDirectory() as td:
            shot = os.path.join(td, "win.ppm")
            env = dict(os.environ, SDL_VIDEODRIVER="dummy")
            r = subprocess.run([BIN] + ["--auto", "default", "--seconds", "0.2", "--shot", shot], capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            d = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertGreaterEqual(d["frames"], 1)
            with open(shot, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertGreater(len(data), 100000)


if __name__ == "__main__":
    unittest.main()
