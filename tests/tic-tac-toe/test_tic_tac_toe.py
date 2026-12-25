"""Tests for tic-tac-toe (native CLI + proof mode)."""
import os
import subprocess
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "apps", "tic-tac-toe")
BIN = os.path.join(PROJ, "bin", "tic-tac-toe")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


class TicTacToeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_proof_mode(self):
        env = dict(os.environ, CPLUS_PROOF="1")
        r = subprocess.run([BIN], capture_output=True, text=True, env=env, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("TIC_TAC_TOE moves=5 winner=1", r.stdout)

    def test_quit_and_moves(self):
        r = subprocess.run([BIN], input="5\nq\n", capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("C+ CLI tic-tac-toe", r.stdout)
        self.assertIn("bye", r.stdout)
        self.assertIn("| X |", r.stdout)

    def test_invalid_cell(self):
        r = subprocess.run([BIN], input="5\n1\nq\n", capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("already taken", r.stdout)


if __name__ == "__main__":
    unittest.main()
