#!/usr/bin/env python3
"""End-to-end test for the raylib Retro Maze 3D game."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "games-3d", "retro-maze-3d")
BIN = os.path.join(PROJ, "bin", "retro-maze-3d")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class RetroMazeTests(unittest.TestCase):
    def test_proof(self):
        ensure_built()
        os.makedirs(os.path.join(PROJ, "screenshots"), exist_ok=True)
        r = subprocess.run([BIN], cwd=PROJ,
                           env=dict(os.environ, RAYLIB_PROOF="1"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=180)
        if r.returncode != 0 and ("OpenGL" in r.stdout or "GLFW" in r.stdout
                                  or "DISPLAY" in r.stdout):
            self.skipTest("no OpenGL context on this runner: " + r.stdout[-300:])
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertIn("RETRO_MAZE_3D frames=45 screen=3", r.stdout)
        shot = os.path.join(PROJ, "screenshots", "retro_maze_3d.png")
        self.assertTrue(os.path.exists(shot), "screenshot was not written")
        with open(shot, "rb") as f:
            self.assertEqual(f.read(4), b"\x89PNG")


if __name__ == "__main__":
    unittest.main()
