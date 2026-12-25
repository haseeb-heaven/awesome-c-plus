#!/usr/bin/env python3
"""End-to-end test for the SDL3 Snake game."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "games-3d", "snake")
BIN = os.path.join(PROJ, "bin", "snake")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class SnakeTests(unittest.TestCase):
    def test_proof(self):
        ensure_built()
        r = subprocess.run([BIN], cwd=PROJ,
                           env=dict(os.environ, GUI_PROOF="1", SDL_VIDEODRIVER="dummy"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertIn("SNAKE_GUI", r.stdout)


if __name__ == "__main__":
    unittest.main()
