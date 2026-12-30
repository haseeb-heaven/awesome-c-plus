"""End-to-end tests for games/sky-dash — a faithful Modern C+ port of
haseeb-heaven/awesome-goose src/games2d/sky_dash/sky_dash.goose.

Covers, headless and deterministically:

  * the in-binary self-test (rooftop generation, double jump, slide hitbox,
    coin/shield pickup, shield absorption, laser death, gap fall, scoring,
    speed ramp, demo autopilot, determinism, renderer);
  * the scripted demo run (`--demo --frames N`) state and frame hash;
  * real input: SPACE jump, S slide, pause;
  * the headless benchmark JSON row;
  * PPM frame capture and PNG screenshot output (960x540);
  * the committed screenshots and the macOS release binary in dist/.

Run:  python3 -m unittest tests/sky-dash/test_sky_dash.py -v
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "sky-dash")
BIN = os.path.join(PROJ, "bin", "sky-dash")
DIST = os.path.join(PROJ, "dist", "sky-dash-macos-arm64")
SHOTS = os.path.join(ROOT, "docs", "screenshots", "sky-dash")

SPACE = 1 << 8
S_KEY = 1 << 6
P_KEY = 1 << 21
R_KEY = 1 << 12


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "sky-dash binary missing"


def run(args, timeout=180):
    ensure_built()
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout, cwd=ROOT)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def shot(td, name, *args):
    path = os.path.join(td, name + ".ppm")
    return jline(run(["--shot", path] + list(args)))


def ppm_info(path):
    with open(path, "rb") as f:
        data = f.read()
    header = data.split(b"\n", 3)
    assert data[:2] == b"P6", "PPM magic"
    w, h = [int(v) for v in header[1].split()]
    assert header[2] == b"255"
    body = header[3]
    assert len(body) == w * h * 3
    return w, h, body


class SkyDashTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.td = tempfile.mkdtemp(prefix="sky-dash-test-")

    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (21 checks)", r.stdout)
        self.assertNotIn("FAIL ", r.stdout)
        for tag in [
            "runner starts on ground with 2 jumps",
            "first jump state (vy -585, one jump left, sfx)",
            "double jump consumes the second jump (vy -540)",
            "no third jump while airborne",
            "slide shrinks the player height to 24",
            "coin and shield pickup",
            "shield absorbs a laser hit (invulnerable 1s)",
            "laser hit without a shield ends the run",
            "first rooftop 520 wide at y 390, next rooftop starts at x 602 (gap 82)",
            "falling below the rooftops ends the run",
            "slide in the air fast-falls at vy 520",
            "score = distance * 5 + coins * 25, best tracks the high score",
            "speed = 340 + distance * 0.025",
            "speed caps at 620",
            "demo autopilot survives 10 seconds of rooftops and collects coins",
            "scripted 900-frame demo run is deterministic",
        ]:
            self.assertIn(tag, r.stdout)
        t = run(["--test"])
        self.assertEqual(t.returncode, 0, t.stdout + t.stderr)
        self.assertIn("SELFTEST PASSED", t.stdout)

    def test_help_mentions_modes(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ["--selftest", "--bench", "--shot", "--screenshot", "--demo"]:
            self.assertIn(flag, r.stdout)

    def test_bench_json_and_speed(self):
        d = jline(run(["--bench", "120"]))
        self.assertEqual(d["frames"], 120)
        self.assertGreater(d["ms_per_frame"], 0.0)
        self.assertGreater(d["fps"], 60.0)
        self.assertNotEqual(d["hash"], "00000000")
        self.assertGreater(d["score"], 0)
        self.assertEqual(d["best"], d["score"])

    def test_bench_is_deterministic(self):
        a = jline(run(["--bench", "90"]))
        b = jline(run(["--bench", "90"]))
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a["score"], b["score"])
        self.assertEqual(a["distance"], b["distance"])

    def test_demo_shot_state_and_ppm(self):
        path = os.path.join(self.td, "demo150.ppm")
        d = jline(run(["--shot", path, "--demo", "--frames", "150"]))
        self.assertEqual(d["ok"], 1)
        self.assertEqual(d["score"], 340)
        self.assertEqual(d["distance"], 68.2)
        self.assertEqual(d["best"], 340)
        self.assertEqual(d["game_over"], 0)
        w, h, body = ppm_info(path)
        self.assertEqual((w, h), (960, 540))
        colors = set()
        for i in range(0, len(body), 3 * 211):
            colors.add(body[i:i + 3])
        self.assertGreater(len(colors), 16, "frame contains the layered skyline")
        again = jline(run(["--shot", os.path.join(self.td, "demo150b.ppm"), "--demo", "--frames", "150"]))
        self.assertEqual(d["hash"], again["hash"], "demo frame is deterministic")

    def test_png_screenshot(self):
        path = os.path.join(self.td, "demo.png")
        d = jline(run(["--screenshot", path, "--demo", "--frames", "150"]))
        self.assertEqual(d["ok"], 1)
        with open(path, "rb") as f:
            data = f.read(24)
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(data[12:16], b"IHDR")
        w = int.from_bytes(data[16:20], "big")
        h = int.from_bytes(data[20:24], "big")
        self.assertEqual((w, h), (960, 540))

    def test_jump_slide_and_pause_input(self):
        jumped = shot(self.td, "jump", "--frames", "5", "--press", str(SPACE))
        self.assertEqual(jumped["jumps_left"], 1, "SPACE triggers the first jump")
        self.assertEqual(jumped["on_ground"], 0)
        self.assertLess(jumped["vy"], 0.0, "the runner is rising")
        slid = shot(self.td, "slide", "--frames", "1", "--held", str(S_KEY))
        self.assertGreater(slid["slide_t"], 0.3, "holding S starts a 0.42s slide")
        self.assertEqual(slid["on_ground"], 1)
        double = shot(self.td, "double", "--frames", "1", "--held", str(SPACE))
        self.assertEqual(double["jumps_left"], 1, "holding jump fires it once per frame")
        paused = shot(self.td, "pause", "--frames", "20", "--press", str(P_KEY))
        self.assertEqual(paused["paused"], 1, "P pauses the run")
        self.assertEqual(paused["distance"], 0.0, "a paused run does not advance")
        restarted = shot(self.td, "restart", "--frames", "40", "--press", str(R_KEY))
        self.assertEqual(restarted["paused"], 0, "R clears the pause")
        self.assertGreater(restarted["distance"], 10.0, "R restarts the run and it advances again")

    def test_falling_into_a_gap_ends_the_run(self):
        d = shot(self.td, "wipeout", "--frames", "150")
        self.assertEqual(d["game_over"], 1, "no input -> the runner misses the first gap")

    def test_screenshots_present(self):
        for name in ["gameplay.png", "rooftops.png", "wipeout.png"]:
            p = os.path.join(SHOTS, name)
            self.assertTrue(os.path.exists(p), "missing screenshot %s" % name)
            with open(p, "rb") as f:
                data = f.read(24)
            self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n", "%s is a PNG" % name)
            w = int.from_bytes(data[16:20], "big")
            h = int.from_bytes(data[20:24], "big")
            self.assertEqual((w, h), (960, 540), "%s is 960x540" % name)

    def test_release_dist_binary(self):
        if sys.platform != "darwin":
            self.skipTest("dist/sky-dash-macos-arm64 is the committed macOS release binary")
        if not os.path.exists(DIST):
            self.skipTest("dist binary is built on macOS arm64 only")
        self.assertTrue(os.access(DIST, os.X_OK), "dist binary must be executable")
        r = subprocess.run([DIST, "--selftest"], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (21 checks)", r.stdout)


if __name__ == "__main__":
    unittest.main()
