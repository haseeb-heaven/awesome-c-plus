#!/usr/bin/env python3
"""End-to-end test for the raylib maze game."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "games-3d", "maze-3d")
BIN = os.path.join(PROJ, "bin", "maze-3d")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class Maze3DTests(unittest.TestCase):
    def test_proof(self):
        ensure_built()
        r = subprocess.run([BIN], cwd=PROJ,
                           env=dict(os.environ, RAYLIB_PROOF="1"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=180)
        if r.returncode != 0 and ("GLFW" in r.stdout or "OpenGL" in r.stdout
                                  or "DISPLAY" in r.stdout):
            self.skipTest("no OpenGL context on this runner: " + r.stdout[-300:])
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertIn("MAZE3D_GUI", r.stdout)


if __name__ == "__main__":
    unittest.main()
