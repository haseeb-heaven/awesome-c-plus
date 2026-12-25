#!/usr/bin/env python3
"""End-to-end test for the sokol Pac-Man port."""
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "games-3d", "pacman")
BIN = os.path.join(PROJ, "bin", "pacman")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class PacmanTests(unittest.TestCase):
    def test_proof(self):
        ensure_built()
        with tempfile.TemporaryDirectory() as tmp:
            r = subprocess.run([BIN], cwd=tmp,
                               env=dict(os.environ, PACMAN_PROOF="1"),
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, timeout=180)
            if r.returncode != 0 and ("OpenGL" in r.stdout or "GLFW" in r.stdout
                                      or "Metal" in r.stdout):
                self.skipTest("no GPU context on this runner: " + r.stdout[-300:])
            self.assertEqual(r.returncode, 0, r.stdout[-1500:])
            self.assertIn("PACMAN_GAME frames=90 gamestate=1 score=", r.stdout)
            ppm = os.path.join(tmp, "pacman.ppm")
            self.assertTrue(os.path.exists(ppm), "pacman.ppm was not written")
            with open(ppm, "rb") as f:
                self.assertEqual(f.read(2), b"P6")


if __name__ == "__main__":
    unittest.main()
