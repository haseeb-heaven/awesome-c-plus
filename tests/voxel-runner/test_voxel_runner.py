"""End-to-end tests for voxel-runner — 3D endless cyber-highway runner (C+ port
of Goose voxel_runner). Runs the release binary headlessly (hidden SDL3 +
OpenGL 3.3 context, no window shown):

  * --test proves the deterministic game rules and mesh builder
  * --bench N times the full GPU frame (step + mesh batch + draw + HUD)
  * --screenshot writes a PPM frame; the demo run reproduces the Goose state
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "voxel-runner")
BIN = os.path.join(PROJ, "bin", "voxel-runner")
DIST = os.path.join(PROJ, "dist", "voxel-runner-macos-arm64")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "binary must exist after build.sh"


def run(args, timeout=180):
    ensure_built()
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout, cwd=ROOT)


def read_header(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:2] == b"P6", "PPM must be binary P6"
    parts = data.split(b"\n", 3)
    w, h = [int(v) for v in parts[1].split()]
    assert parts[2] == b"255"
    return w, h, parts[3]


class VoxelRunnerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest_passes(self):
        r = run(["--test"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (11 checks)", r.stdout)
        passes = [l for l in r.stdout.splitlines() if l.startswith("PASS ")]
        self.assertEqual(len(passes), 11, r.stdout)
        self.assertNotIn("FAIL ", r.stdout)

    def test_bench_json_and_gpu_speed(self):
        r = run(["--bench", "120"])
        self.assertEqual(r.returncode, 0, r.stderr)
        row = json.loads(r.stdout.strip().splitlines()[-1])
        self.assertEqual(row["frames"], 120)
        self.assertGreater(row["ms_per_frame"], 0.0)
        self.assertGreater(row["fps"], 60.0)
        self.assertNotEqual(row["hash"], "00000000")
        self.assertGreater(row["verts"], 200)
        self.assertGreater(row["indices"], 300)
        self.assertGreater(row["score"], 0)

    def test_bench_is_deterministic(self):
        a = json.loads(run(["--bench", "90"]).stdout.strip().splitlines()[-1])
        b = json.loads(run(["--bench", "90"]).stdout.strip().splitlines()[-1])
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a["score"], b["score"])
        self.assertEqual(a["distance"], b["distance"])
        self.assertEqual(a["verts"], b["verts"])

    def test_demo_shot_reproduces_goose_demo_state(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "frame.ppm")
            r = run(["--demo", "--frames", "120", "--screenshot", out])
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            payload = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertTrue(payload["ok"])
            # Goose's own `--demo --frames 120` screenshot reads SCORE: 138, DIST: 38m.
            self.assertEqual(payload["score"], 138)
            self.assertEqual(payload["distance"], 38)
            w, h, pixels = read_header(out)
            self.assertEqual((w, h), (960, 600))
            self.assertEqual(len(pixels), 960 * 600 * 3)
            self.assertGreater(len(set(pixels)), 24, "frame must contain real 3D drawing")
            # second run must hash identically (deterministic GPU frame)
            out2 = os.path.join(tmp, "frame2.ppm")
            r2 = run(["--demo", "--frames", "120", "--screenshot", out2])
            p2 = json.loads(r2.stdout.strip().splitlines()[-1])
            self.assertEqual(payload["hash"], p2["hash"])

    def test_shot_custom_size_and_hud(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = os.path.join(tmp, "small.ppm")
            r = run(["--screenshot", out, "--frames", "30", "--size", "640x480"])
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            payload = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertTrue(payload["ok"])
            w, h, pixels = read_header(out)
            self.assertEqual((w, h), (640, 480))
            self.assertEqual(len(pixels), 640 * 480 * 3)
            # the HUD cyan score text (110,235,255) must be present in the top band
            top = pixels[: 640 * 80 * 3]
            found = any(top[i:i + 3] == bytes((110, 235, 255)) for i in range(0, len(top), 3))
            self.assertTrue(found, "HUD score text must be drawn")

    def test_help_mentions_modes(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ("--test", "--bench", "--screenshot", "--demo", "--size"):
            self.assertIn(flag, r.stdout)

    def test_release_dist_binary(self):
        if sys.platform != "darwin":
            self.skipTest("dist/voxel-runner-macos-arm64 is the committed macOS release binary")
        if not os.path.exists(DIST):
            self.skipTest("dist binary is built on macOS arm64 only")
        self.assertTrue(os.access(DIST, os.X_OK), "dist binary must be executable")
        r = subprocess.run([DIST, "--test"], capture_output=True, text=True, timeout=180)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (11 checks)", r.stdout)


if __name__ == "__main__":
    unittest.main()
