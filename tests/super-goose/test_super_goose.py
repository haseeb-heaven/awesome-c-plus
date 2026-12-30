"""End-to-end tests for games/super-goose — a faithful Modern C+ port of
haseeb-heaven/awesome-goose src/games2d/super_goose/super_goose.goose
(Super Goose Bros).

Covers, headless and deterministically:

  * the in-binary self-test (73 checks: all four worlds' layouts, flagpoles,
    pipes, pits, checkpoints, jump/stomp/bonk physics, Golden Feather,
    progression 1-1 -> 1-4, per-world retry, checkpoint respawn, atomic JSON
    save/load round-trip, corrupt save handling, demo AI, determinism);
  * the scripted demo run (`--demo --frames N`) state and frame hash;
  * all four world palettes/layouts through `--world N`;
  * persistent save and resume through the headless `--play` mode;
  * PPM frame capture and PNG screenshot output (960x540);
  * the committed screenshots and the macOS release binary in dist/.

Run:  python3 -m unittest tests/super-goose/test_super_goose.py -v
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "super-goose")
BIN = os.path.join(PROJ, "bin", "super-goose")
DIST = os.path.join(PROJ, "dist", "super-goose-macos-arm64")
SHOTS = os.path.join(ROOT, "docs", "screenshots", "super-goose")

TILE = 36.0


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True,
                       capture_output=True, text=True)
    assert os.path.exists(BIN), "super-goose binary missing"


def run(args, timeout=240, env=None):
    ensure_built()
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout,
                          cwd=ROOT, env=env)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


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


class SuperGooseTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.td = tempfile.mkdtemp(prefix="super-goose-test-")

    def test_selftest_passes(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (73 checks)", r.stdout)
        self.assertNotIn("FAIL ", r.stdout)
        for tag in [
            "initial game state: world 1-1, 3 lives",
            "hero rests solidly on the ground tile",
            "jump launches the hero upward (vy < 0)",
            "head-bonking '?' block awards a coin and turns into 'U'",
            "head-bonking 'M' block releases the Golden Feather power-up",
            "collecting the feather makes Super Goose big (+500)",
            "stomping an enemy from above kills it and bounces the hero (-380, +200)",
            "standing jump apex easily clears a 3-tile pipe (>= 3.8 tiles)",
            "coyote time allows a jump in the air window (0.10s)",
            "world 1-4: lava moat at x 54..55, stone bridge x 53..58 at row 9, checkpoint 59",
            "hero clears the pipe cleanly in world 1-2, 1-3 and 1-4",
            "worlds progress sequentially 1 -> 2 -> 3 -> 4",
            "completing World 1-4 sets won_game = true",
            "retrying world 1-3 before the checkpoint resumes its start",
            "crossing the checkpoint flag activates it and triggers a save",
            "dying after the checkpoint respawns at the world 1-3 checkpoint",
            "continuing after game over resumes the world 1-3 checkpoint",
            "save_progress_file writes the JSON atomically",
            "load_progress_file round-trips every field",
            "apply_save_data resumes world 1-3 at the checkpoint",
            "corrupt save JSON fails cleanly and resets the defaults",
            "Super Goose loses the power-up and gains 1.4s invulnerability instead of a life",
            "patrolling foe reverses at the cliff edge",
            "demo controller runs, jumps and bonks blocks for 10 seconds",
            "scripted 600-frame demo run is deterministic",
        ]:
            self.assertIn(tag, r.stdout)
        t = run(["--test"])
        self.assertEqual(t.returncode, 0, t.stdout + t.stderr)
        self.assertIn("SELFTEST PASSED", t.stdout)

    def test_help_mentions_modes(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for flag in ["--selftest", "--bench", "--shot", "--screenshot", "--demo", "--play"]:
            self.assertIn(flag, r.stdout)

    def test_bench_json_and_speed(self):
        d = jline(run(["--bench", "120"]))
        self.assertEqual(d["frames"], 120)
        self.assertGreater(d["ms_per_frame"], 0.0)
        self.assertGreater(d["fps"], 60.0)
        self.assertNotEqual(d["hash"], "00000000")
        self.assertEqual(d["world"], 1)
        self.assertGreaterEqual(d["score"], 1250)
        self.assertGreaterEqual(d["coins"], 7)

    def test_bench_is_deterministic(self):
        a = jline(run(["--bench", "90"]))
        b = jline(run(["--bench", "90"]))
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a["score"], b["score"])
        self.assertEqual(a["px"], b["px"])

    def test_demo_shot_state_and_ppm(self):
        path = os.path.join(self.td, "demo240.ppm")
        d = jline(run(["--shot", path, "--demo", "--frames", "240"]))
        self.assertEqual(d["ok"], 1)
        self.assertEqual(d["world"], 1)
        self.assertEqual(d["score"], 1350, "the demo grabbed one more coin in 4 seconds")
        self.assertEqual(d["coins"], 8)
        self.assertEqual(d["big"], 1, "the demo starts powered up")
        self.assertEqual(d["lives"], 3)
        self.assertAlmostEqual(d["px"], 1054.0, places=1)
        w, h, body = ppm_info(path)
        self.assertEqual((w, h), (960, 540))
        colors = set()
        for i in range(0, len(body), 3 * 211):
            colors.add(body[i:i + 3])
        self.assertGreater(len(colors), 16, "frame contains the full meadow scene")
        again = jline(run(["--shot", os.path.join(self.td, "demo240b.ppm"), "--demo", "--frames", "240"]))
        self.assertEqual(d["hash"], again["hash"], "demo frame is deterministic")

    def test_four_worlds_render_distinct_palettes(self):
        hashes = set()
        for w in (1, 2, 3, 4):
            d = jline(run(["--shot", os.path.join(self.td, "w%d.ppm" % w),
                           "--demo", "--frames", "30", "--world", str(w)]))
            self.assertEqual(d["world"], w)
            self.assertEqual(d["score"], 1250)
            self.assertEqual(d["coins"], 7)
            hashes.add(d["hash"])
        self.assertEqual(len(hashes), 4, "each world renders a distinct frame")

    def test_png_screenshot(self):
        path = os.path.join(self.td, "world4.png")
        d = jline(run(["--screenshot", path, "--demo", "--frames", "30", "--world", "4"]))
        self.assertEqual(d["ok"], 1)
        with open(path, "rb") as f:
            data = f.read(24)
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(data[12:16], b"IHDR")
        w = int.from_bytes(data[16:20], "big")
        h = int.from_bytes(data[20:24], "big")
        self.assertEqual((w, h), (960, 540))

    def test_play_saves_and_resumes_at_checkpoint(self):
        save = os.path.join(self.td, "save.json")
        r = jline(run(["--play", "1800", "--demo", "--save", save]))
        self.assertEqual(r["resumed"], 0)
        self.assertGreaterEqual(r["saves"], 1, "checkpoint/level events persist the save")
        self.assertGreaterEqual(r["world"], 2, "the demo AI clears world 1-1 and moves on")
        with open(save) as f:
            saved = json.load(f)
        self.assertEqual(saved["version"], 1)
        for key in ("world_num", "unlocked_world", "checkpoint", "score", "coins", "big"):
            self.assertIn(key, saved)
        self.assertEqual(saved["world_num"], r["world"])
        self.assertGreaterEqual(saved["unlocked_world"], 2)
        resumed = jline(run(["--play", "1", "--demo", "--save", save]))
        self.assertEqual(resumed["resumed"], 1, "the second run loads the save")
        self.assertEqual(resumed["world"], saved["world_num"])
        self.assertEqual(resumed["checkpoint"], 1, "resumes at the mid-stage checkpoint")
        self.assertEqual(resumed["score"], saved["score"])
        self.assertEqual(resumed["coins"], saved["coins"])
        self.assertEqual(resumed["big"], saved["big"])
        # checkpoint 52 of world 1-2 -> px == 52 * 36 = 1872 (checkpoint tx, 1 tile off the floor)
        self.assertAlmostEqual(resumed["px"], 52 * TILE, delta=2.0,
                               msg="hero respawns on the checkpoint tile (one demo frame of drift)")

    def test_corrupt_save_is_ignored(self):
        save = os.path.join(self.td, "corrupt.json")
        with open(save, "w") as f:
            f.write("{\"world_num\":")
        r = jline(run(["--play", "1", "--demo", "--save", save]))
        self.assertEqual(r["resumed"], 0)
        self.assertEqual(r["world"], 1)
        self.assertEqual(r["checkpoint"], 0)
        self.assertEqual(r["lives"], 3)
        self.assertEqual(r["game_over"], 0)

    def test_shot_never_touches_the_default_save(self):
        home = tempfile.mkdtemp(prefix="super-goose-home-")
        env = dict(os.environ)
        env["HOME"] = home
        d = jline(run(["--shot", os.path.join(self.td, "no-save.ppm"), "--demo", "--frames", "30"], env=env))
        self.assertEqual(d["ok"], 1)
        self.assertFalse(os.path.exists(os.path.join(home, ".cplus_super_goose_save.json")),
                         "screenshot/demo runs must not write the persistent save")

    def test_screenshots_present(self):
        for name in ["gameplay.png", "start.png", "world1-2.png", "world1-3.png", "world1-4.png"]:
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
            self.skipTest("dist/super-goose-macos-arm64 is the committed macOS release binary")
        if not os.path.exists(DIST):
            self.skipTest("dist binary is built on macOS arm64 only")
        self.assertTrue(os.access(DIST, os.X_OK), "dist binary must be executable")
        r = subprocess.run([DIST, "--selftest"], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASSED (73 checks)", r.stdout)


if __name__ == "__main__":
    unittest.main()
