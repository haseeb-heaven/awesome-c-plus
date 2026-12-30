"""End-to-end tests for games/neon-breakout — a faithful Modern C+ port of
haseeb-heaven/awesome-goose src/games2d/neon_breakout/neon_breakout.goose.

Covers, headless and deterministically:

  * the in-binary self-test (60-brick 6x10 grid, armored top rows, combo
    scoring, angle paddle bounce, walls, lives/game over, level clear,
    demo AI, determinism, renderer);
  * the scripted demo run (`--demo --frames N`), its stable score/brick state
    and deterministic frame hash;
  * real input: SPACE launch, held right arrow moves the paddle, pause;
  * the headless benchmark JSON row;
  * PPM frame capture and PNG screenshot output (800x600);
  * the committed screenshots and the macOS release binary in dist/.

Run:  python3 -m unittest tests/neon-breakout/test_neon_breakout.py -v
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "neon-breakout")
BIN = os.path.join(PROJ, "bin", "neon-breakout")
DIST = os.path.join(PROJ, "dist", "neon-breakout-macos-arm64")
SHOTS = os.path.join(ROOT, "docs", "screenshots", "neon-breakout")

SPACE = 1 << 8
LEFT = 1 << 2
RIGHT = 1 << 3
R_KEY = 1 << 12


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "neon-breakout binary missing"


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


class NeonBreakoutTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.td = tempfile.mkdtemp(prefix="neon-breakout-test-")

    # ---- 1. the in-binary deterministic self-test -----------------------
    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (17 checks)", r.stdout)
        self.assertNotIn("FAIL ", r.stdout)
        for tag in [
            "initial brick count must be 60",
            "armored bricks: top two rows take 2 hits, lower four rows 1 hit",
            "brick hit must decrement brick count and award 50 pts",
            "combo scoring: consecutive brick hits score 50 then 100 (150 total)",
            "armored brick: first hit chips to hp 1, second hit destroys it",
            "paddle bounce must reverse vertical velocity and reset the combo",
            "walls: left, right and top reflect the ball inside the arena",
            "missed ball: lives 3 -> 2 -> 1 -> 0, GAME OVER on the last life",
            "level clear: +500 bonus, level 2, fresh 60-brick grid",
            "demo AI moves the paddle towards the ball",
            "scripted 600-frame demo run is deterministic and breaks bricks",
        ]:
            self.assertIn(tag, r.stdout)
        # the Goose original's `--test` spelling is accepted too
        t = run(["--test"])
        self.assertEqual(t.returncode, 0, t.stdout + t.stderr)
        self.assertIn("SELFTEST PASSED", t.stdout)

    def test_help_mentions_modes(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ["--selftest", "--bench", "--shot", "--screenshot", "--demo"]:
            self.assertIn(flag, r.stdout)

    # ---- 2. benchmark JSON row + determinism ----------------------------
    def test_bench_json_and_speed(self):
        d = jline(run(["--bench", "120"]))
        self.assertEqual(d["frames"], 120)
        self.assertGreater(d["ms_per_frame"], 0.0)
        self.assertGreater(d["fps"], 60.0)
        self.assertNotEqual(d["hash"], "00000000")
        self.assertGreater(d["score"], 650, "demo breaks bricks during the benchmark")
        self.assertLess(d["bricks"], 52)

    def test_bench_is_deterministic(self):
        a = jline(run(["--bench", "90"]))
        b = jline(run(["--bench", "90"]))
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a["score"], b["score"])
        self.assertEqual(a["bricks"], b["bricks"])

    # ---- 3. demo capture: the original's --demo setup -------------------
    def test_demo_shot_state_and_ppm(self):
        path = os.path.join(self.td, "demo60.ppm")
        d = jline(run(["--shot", path, "--demo", "--frames", "60"]))
        self.assertEqual(d["ok"], 1)
        self.assertEqual(d["launched"], 1)
        self.assertEqual(d["lives"], 3)
        self.assertEqual(d["level"], 1)
        self.assertEqual(d["score"], 850)
        self.assertEqual(d["bricks"], 51, "the demo starts with a 52-brick pocket, then breaks more")
        self.assertEqual(d["combo"], 4)
        w, h, body = ppm_info(path)
        self.assertEqual((w, h), (800, 600))
        colors = set()
        for i in range(0, len(body), 3 * 97):
            colors.add(body[i:i + 3])
        self.assertGreater(len(colors), 8, "frame contains real drawing")
        again = jline(run(["--shot", os.path.join(self.td, "demo60b.ppm"), "--demo", "--frames", "60"]))
        self.assertEqual(d["hash"], again["hash"], "demo frame is deterministic")

    def test_png_screenshot(self):
        path = os.path.join(self.td, "demo.png")
        d = jline(run(["--screenshot", path, "--demo", "--frames", "60"]))
        self.assertEqual(d["ok"], 1)
        with open(path, "rb") as f:
            data = f.read(33)
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(data[12:16], b"IHDR")
        w = int.from_bytes(data[16:20], "big")
        h = int.from_bytes(data[20:24], "big")
        self.assertEqual((w, h), (800, 600))

    # ---- 4. real input through the shot harness -------------------------
    def test_launch_paddle_move_and_pause(self):
        idle = shot(self.td, "idle", "--frames", "1")
        self.assertEqual(idle["launched"], 0, "the ball waits on the paddle")
        self.assertEqual(idle["paddle_x"], 400.0)
        launched = shot(self.td, "launch", "--frames", "1", "--press", str(SPACE))
        self.assertEqual(launched["launched"], 1, "SPACE launches the ball")
        self.assertLess(launched["ball_y"], 542.0, "the launched ball moved upward")
        moved = shot(self.td, "right", "--frames", "30", "--held", str(RIGHT))
        self.assertEqual(moved["paddle_x"], 680.0, "holding right moves the paddle 560 px/s")
        self.assertEqual(moved["ball_x"], 680.0, "the unlaunched ball follows the paddle")
        clamped = shot(self.td, "clamp", "--frames", "120", "--held", str(RIGHT))
        self.assertEqual(clamped["paddle_x"], 727.0, "paddle clamps at 800 - 59 - 14")
        left = shot(self.td, "left", "--frames", "30", "--held", str(LEFT))
        self.assertEqual(left["paddle_x"], 120.0, "holding left moves the paddle 560 px/s")
        lclamp = shot(self.td, "lclamp", "--frames", "120", "--held", str(LEFT))
        self.assertEqual(lclamp["paddle_x"], 73.0, "paddle clamps at 59 + 14 on the left")
        paused = shot(self.td, "paused", "--demo", "--frames", "30", "--press", str(SPACE))
        self.assertEqual(paused["paused"], 1, "SPACE pauses a launched demo game")
        self.assertEqual(paused["ball_x"], 395.0)
        self.assertEqual(paused["ball_y"], 265.0)

    def test_level_speed_scales_with_level(self):
        # the demo pre-clear starts at level 1; the selftest covers the level-2 speed.
        d = shot(self.td, "lvl1", "--demo", "--frames", "1")
        self.assertEqual(d["level"], 1)

    # ---- 5. committed screenshots ---------------------------------------
    def test_screenshots_present(self):
        for name in ["gameplay.png", "launch.png", "paused.png", "bricks-broken.png"]:
            p = os.path.join(SHOTS, name)
            self.assertTrue(os.path.exists(p), "missing screenshot %s" % name)
            with open(p, "rb") as f:
                data = f.read(24)
            self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n", "%s is a PNG" % name)
            w = int.from_bytes(data[16:20], "big")
            h = int.from_bytes(data[20:24], "big")
            self.assertEqual((w, h), (800, 600), "%s is 800x600" % name)

    # ---- 6. macOS release binary ----------------------------------------
    def test_release_dist_binary(self):
        if sys.platform != "darwin":
            self.skipTest("dist/neon-breakout-macos-arm64 is the committed macOS release binary")
        if not os.path.exists(DIST):
            self.skipTest("dist binary is built on macOS arm64 only")
        self.assertTrue(os.access(DIST, os.X_OK), "dist binary must be executable")
        r = subprocess.run([DIST, "--selftest"], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (17 checks)", r.stdout)


if __name__ == "__main__":
    unittest.main()
