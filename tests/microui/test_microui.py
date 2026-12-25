#!/usr/bin/env python3
"""End-to-end test for the microui GUI app."""
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "apps-desktop", "microui")
BIN = os.path.join(PROJ, "bin", "microui")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class MicrouiTests(unittest.TestCase):
    def test_proof(self):
        ensure_built()
        out = os.path.join(PROJ, "out")
        os.makedirs(out, exist_ok=True)
        r = subprocess.run([BIN], cwd=PROJ,
                           env=dict(os.environ, UI_PROOF="1", SDL_VIDEODRIVER="dummy"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertIn("MICROUI frames=", r.stdout)
        bmp = os.path.join(out, "microui.bmp")
        self.assertTrue(os.path.exists(bmp), "out/microui.bmp was not written")
        with open(bmp, "rb") as f:
            self.assertEqual(f.read(2), b"BM")


if __name__ == "__main__":
    unittest.main()
