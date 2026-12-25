#!/usr/bin/env python3
"""End-to-end tests for the sokol OpenGL demos."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "games-3d", "sokol-demos")
BIN = os.path.join(PROJ, "bin")


def ensure_built():
    if not os.path.exists(os.path.join(BIN, "triangle")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class SokolTests(unittest.TestCase):
    def run_demo(self, name, marker):
        ensure_built()
        r = subprocess.run([os.path.join(BIN, name)], cwd=PROJ,
                           env=dict(os.environ, SOKOL_PROOF="1"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=120)
        if r.returncode != 0 and ("OpenGL" in r.stdout or "GLFW" in r.stdout):
            self.skipTest("no OpenGL context on this runner: " + r.stdout[-300:])
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertIn(marker, r.stdout)

    def test_triangle(self):
        self.run_demo("triangle", "SOKOL_TRIANGLE png=")

    def test_cube(self):
        self.run_demo("cube", "SOKOL_CUBE png=")


if __name__ == "__main__":
    unittest.main()
