#!/usr/bin/env python3
"""End-to-end tests for ctools — C+ shell shims and aliases (the original ctools_test.py suite)."""
import os
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "cli-devtools", "ctools")
BIN = os.path.join(PROJ, "bin", "ctools")


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class CtoolsTests(unittest.TestCase):
    def test_e2e_suite(self):
        ensure_built()
        env = dict(os.environ, CTOOLS_BIN=BIN)
        r = subprocess.run([sys.executable, os.path.join(HERE, "suite.py")],
                           env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:])
        self.assertIn("0 failed", r.stdout)


if __name__ == "__main__":
    unittest.main()
