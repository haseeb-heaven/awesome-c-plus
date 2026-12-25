"""End-to-end tests for marrow-diorama (voxel sandbox, chunk mesher, raytracer)."""
import json
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games-3d", "marrow-diorama")
BIN = os.path.join(PROJ, "bin", "marrow-diorama")


def run(args, timeout=180):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


class MarrowDioramaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout)
        out = r.stdout
        self.assertIn("SELFTEST PASSED", out)
        self.assertIn("PASS mesher faces 1 block=6 2 blocks=10 3x3x3=54", out)
        self.assertIn("PASS terrain deterministic", out)
        self.assertIn("PASS placement changes world", out)
        self.assertIn("PASS voxel raycast hit", out)
        self.assertIn("PASS scripted edits", out)

    def test_headless_frames_and_mesh_stats(self):
        a = jline(run(["--frames", "40"]))
        b = jline(run(["--frames", "40"]))
        self.assertEqual(a["mode"], "frames")
        self.assertEqual(a["frames"], 40)
        self.assertEqual(a["chunks"], 8)
        self.assertGreater(a["faces"], 5000)
        self.assertEqual(a["verts"], a["faces"] * 4)
        self.assertEqual(a["placed"], 2)
        self.assertEqual(a["removed"], 1)
        a.pop("fps"); b.pop("fps")
        self.assertEqual(a, b, "headless run must be deterministic")
        c = jline(run(["--frames", "90"]))
        self.assertGreaterEqual(c["placed"], 2)
        self.assertGreaterEqual(c["removed"], 1)
        self.assertNotEqual(a["world_hash"], c["world_hash"])
        self.assertNotEqual(a["frame_hash"], c["frame_hash"])

    def test_ppm_frame(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "d.ppm")
            d = jline(run(["--frames", "15", "--ppm", out]))
            with open(out, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertEqual(len(data), len(b"P6\n960 600\n255\n") + 960 * 600 * 3)
            self.assertGreater(len(set(data[16::307])), 40)
            self.assertNotEqual(d["frame_hash"], "00000000")

    def test_bench(self):
        d = jline(run(["--bench", "30"]))
        self.assertEqual(d["mode"], "bench")
        self.assertEqual(d["frames"], 30)
        self.assertGreater(d["fps"], 5.0)
        self.assertGreater(d["mesh_ms_per_world"], 0.0)
        self.assertGreater(d["faces"], 5000)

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
