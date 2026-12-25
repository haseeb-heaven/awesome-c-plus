#!/usr/bin/env python3
"""End-to-end test for the CLI tic-tac-toe game."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "games-3d", "tic-tac-toe")
BIN = os.path.join(PROJ, "bin", "tic-tac-toe")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class TicTacToeTests(unittest.TestCase):
    def test_proof(self):
        ensure_built()
        r = subprocess.run([BIN], env=dict(os.environ, CPLUS_PROOF="1"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertIn("TIC_TAC_TOE", r.stdout)


if __name__ == "__main__":
    unittest.main()
