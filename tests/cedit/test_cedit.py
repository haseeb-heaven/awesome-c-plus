#!/usr/bin/env python3
"""End-to-end tests for cedit — the SDL3 Markdown editor in C+."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "apps-desktop", "cedit")


class CeditTests(unittest.TestCase):
    def test_e2e_suite(self):
        env = dict(os.environ, SDL_VIDEODRIVER="dummy")
        r = subprocess.run(["sh", os.path.join(HERE, "run_tests.sh")],
                           cwd=PROJ, env=env, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, timeout=600)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:])
        self.assertIn("failed=0", r.stdout)


if __name__ == "__main__":
    unittest.main()
