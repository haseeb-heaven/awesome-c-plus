"""End-to-end tests for formula-cplus (procedural racing, 5 circuits, 20 cars)."""
import json
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games-3d", "formula-cplus")
BIN = os.path.join(PROJ, "bin", "formula-cplus")


def run(args, timeout=180):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


class FormulaCplusTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("SELFTEST PASSED", r.stdout)
        self.assertIn("PASS determinism", r.stdout)
        self.assertIn("PASS 20-car grid unique", r.stdout)
        for name in ["APEX RING", "VELVET BAY", "IRON LOOP", "CINDER PARK", "GRAND SPIRAL"]:
            self.assertIn(f"race {name} finished=20/20", r.stdout)

    def test_frames_deterministic(self):
        a = jline(run(["--frames", "180", "--circuit", "0"]))
        b = jline(run(["--frames", "180", "--circuit", "0"]))
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a["circuit"], "APEX RING")
        self.assertEqual(a["finished"], 0)
        self.assertGreater(a["leader_pos"], 0.0)
        self.assertGreater(a["time"], 2.9)
        c = jline(run(["--frames", "180", "--circuit", "2"]))
        self.assertEqual(c["circuit"], "IRON LOOP")
        self.assertNotEqual(a["hash"], c["hash"])

    def test_five_circuit_race_reports(self):
        seen_lengths = set()
        for cid in range(5):
            d = jline(run(["--auto", "race", "--circuit", str(cid), "--laps", "1"]))
            self.assertEqual(d["mode"], "race")
            self.assertEqual(len(d["cars"]), 20)
            self.assertEqual([c["pos"] for c in d["cars"]], list(range(1, 21)))
            self.assertTrue(all(c["finished"] == 1 for c in d["cars"]))
            self.assertTrue(all(0.5 < c["best"] < 120 for c in d["cars"]))
            self.assertTrue(all(c["total"] > 0 for c in d["cars"]))
            # positions are ordered by total time
            totals = [c["total"] for c in d["cars"]]
            self.assertEqual(totals, sorted(totals))
            seen_lengths.add(d["length"])
            self.assertGreater(d["length"], 900)
        self.assertEqual(len(seen_lengths), 5, "five circuits must have distinct lengths")

    def test_race_deterministic(self):
        a = jline(run(["--auto", "race", "--circuit", "1", "--laps", "1"]))
        b = jline(run(["--auto", "race", "--circuit", "1", "--laps", "1"]))
        self.assertEqual(a["cars"], b["cars"])
        self.assertEqual(a["time"], b["time"])

    def test_ppm_frame(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "f.ppm")
            d = jline(run(["--frames", "120", "--ppm", out, "--circuit", "4"]))
            self.assertEqual(d["circuit"], "GRAND SPIRAL")
            data = open(out, "rb").read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertEqual(len(data), len(b"P6\n960 600\n255\n") + 960 * 600 * 3)
            self.assertGreater(len(set(data[16::307])), 12)

    def test_bench(self):
        d = jline(run(["--bench", "120"]))
        self.assertEqual(d["mode"], "bench")
        self.assertEqual(d["cars"], 20)
        self.assertGreater(d["fps"], 30.0)
        self.assertGreater(d["car_steps_per_sec"], 1000.0)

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
            r = subprocess.run([BIN] + ["--circuit", "0", "--laps", "2", "--seconds", "0.2", "--shot", shot], capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            d = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertGreaterEqual(d["frames"], 1)
            with open(shot, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertGreater(len(data), 100000)


if __name__ == "__main__":
    unittest.main()
