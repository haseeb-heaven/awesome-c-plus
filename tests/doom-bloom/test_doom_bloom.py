#!/usr/bin/env python3
"""End-to-end tests for doom-bloom — the C+ DOOM (BLOOM) engine port."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "games-3d", "doom-bloom")
BIN = os.path.join(PROJ, "bin", "doom-bloom")


class DoomBloomTests(unittest.TestCase):
    def test_without_wad_skips_cleanly(self):
        if not os.path.exists(BIN):
            subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        env = dict(os.environ, DOOM_WAD=os.path.join(PROJ, "doom1.wad-does-not-exist"))
        r = subprocess.run([BIN, "--frames", "1"], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, timeout=60, env=env)
        self.assertIn(r.returncode, (0, 3), r.stdout)
        self.assertIn("doom1.wad not found", r.stdout)

    def test_proof(self):
        r = subprocess.run(["sh", os.path.join(HERE, "proof.sh")],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=600)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:])
        self.assertIn("DOOM_CPLUS_TEST", r.stdout)


if __name__ == "__main__":
    unittest.main()
