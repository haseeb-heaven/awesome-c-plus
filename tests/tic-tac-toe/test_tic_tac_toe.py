"""Tests for tic-tac-toe: native SDL3 binary headless modes.

The shipped binary is exercised end to end:
  * --selftest    rules, win/draw detection, minimax (proves Impossible never
                  loses over every player line), Medium win/block, seeded Easy,
                  score flow and renderer animation.
  * --frames N    deterministic headless frames (hash advances, colours, state).
  * --scenario    win / lose / draw / mid demo boards with the documented scores.
  * --shot FILE   real 920x660 PPM frame dump with the winning line highlighted.
  * --bench N     AI + renderer timing line.
"""
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "apps", "tic-tac-toe")
BIN = os.path.join(PROJ, "bin", "tic-tac-toe")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


def run_bin(args, timeout=60):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def parse_kv(line):
    out = {}
    for tok in line.strip().split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


class TicTacToeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest_rules_and_minimax(self):
        r = run_bin(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("TIC_TAC_TOE selftest ok", r.stdout)
        self.assertIn("failed=0", r.stdout)
        self.assertIn("player_wins=0", r.stdout)
        self.assertIn("minimax games=", r.stdout)

    def test_help_lists_controls(self):
        r = run_bin(["--help"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("--selftest", r.stdout)
        self.assertIn("--frames", r.stdout)
        self.assertIn("arrows + Enter", r.stdout)
        self.assertIn("1/2/3 difficulty", r.stdout)

    def test_frames_animate(self):
        r = run_bin(["--frames", "30"])
        self.assertEqual(r.returncode, 0, r.stderr)
        line = [l for l in r.stdout.splitlines() if l.startswith("TIC_TAC_TOE frames=")][-1]
        d = parse_kv(line)
        self.assertEqual(d["frames"], "30")
        self.assertEqual(d["changed"], "1")
        self.assertGreaterEqual(int(d["colors"]), 24)
        self.assertEqual(d["state"], "0")

    def test_frames_deterministic(self):
        a = run_bin(["--frames", "200"]).stdout
        b = run_bin(["--frames", "200"]).stdout
        self.assertEqual(a, b)
        d = parse_kv([l for l in a.splitlines() if l.startswith("TIC_TAC_TOE frames=")][-1])
        self.assertNotEqual(d["first"], d["last"])

    def test_scenarios(self):
        cases = {
            "win": ("1", "2/1/1"),
            "lose": ("2", "1/1/2"),
            "draw": ("3", "1/2/1"),
            "mid": ("0", "0/0/0"),
        }
        for scenario, (state, score) in cases.items():
            with self.subTest(scenario=scenario):
                r = run_bin(["--frames", "4", "--scenario", scenario])
                self.assertEqual(r.returncode, 0, r.stderr)
                d = parse_kv([l for l in r.stdout.splitlines() if l.startswith("TIC_TAC_TOE frames=")][-1])
                self.assertEqual(d["state"], state)
                self.assertEqual(d["score"], score)

    def test_shot_ppm_winning_line(self):
        with tempfile.TemporaryDirectory() as tmp:
            win = os.path.join(tmp, "win.ppm")
            mid = os.path.join(tmp, "mid.ppm")
            r = run_bin(["--frames", "6", "--scenario", "win", "--shot", win])
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(run_bin(["--frames", "6", "--scenario", "mid", "--shot", mid]).returncode, 0)
            with open(win, "rb") as f:
                data = f.read()
            header = b"P6\n920 660\n255\n"
            self.assertTrue(data.startswith(header), data[:20])
            self.assertEqual(len(data), len(header) + 920 * 660 * 3)
            with open(mid, "rb") as f:
                mid_data = f.read()
            self.assertNotEqual(data, mid_data)
            # the win frame draws a gold winning line: find the gold colour
            pixels = data[len(header):]
            gold = 0
            teal = 0
            coral = 0
            for i in range(0, len(pixels), 3 * 173):
                r_, g_, b_ = pixels[i], pixels[i + 1], pixels[i + 2]
                if r_ > 220 and g_ > 170 and b_ < 160:
                    gold += 1
                if r_ < 120 and g_ > 170 and b_ > 200:
                    teal += 1
                if r_ > 220 and 90 < g_ < 170 and 90 < b_ < 170:
                    coral += 1
            self.assertGreater(gold, 0, "winning line gold pixels missing")
            self.assertGreater(teal, 0, "X stroke pixels missing")
            self.assertGreater(coral, 0, "O stroke pixels missing")

    def test_bench_line(self):
        r = run_bin(["--bench", "3"])
        self.assertEqual(r.returncode, 0, r.stderr)
        line = [l for l in r.stdout.splitlines() if l.startswith("TIC_TAC_TOE bench")][-1]
        d = parse_kv(line)
        self.assertEqual(d["games"], "3")
        self.assertEqual(d["render_frames"], "300")
        self.assertGreater(float(d["fps"]), 20.0)

    def test_modern_cplus_sources(self):
        with open(os.path.join(PROJ, "src", "game.hp"), encoding="utf-8") as f:
            game = f.read()
        with open(os.path.join(PROJ, "src", "main.cp"), encoding="utf-8") as f:
            main = f.read()
        self.assertIn("class TicTacToeGame", game)
        self.assertIn("ttt_minimax", game)
        self.assertIn("TTT_IMPOSSIBLE", game)
        self.assertNotIn("--legacy-c", main)
        with open(os.path.join(PROJ, "build.sh"), encoding="utf-8") as f:
            self.assertNotIn("--legacy-c", f.read())


if __name__ == "__main__":
    unittest.main()
