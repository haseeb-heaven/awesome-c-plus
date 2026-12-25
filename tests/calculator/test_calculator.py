#!/usr/bin/env python3
"""End-to-end tests for the C+ calculator (CLI, TUI, Nuklear GUI)."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "apps-desktop", "calculator")
BIN = os.path.join(PROJ, "bin")


def ensure_built():
    if not os.path.exists(os.path.join(BIN, "calculator_cli")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class CalculatorTests(unittest.TestCase):
    def test_cli_proof(self):
        ensure_built()
        r = subprocess.run([os.path.join(BIN, "calculator_cli")],
                           env=dict(os.environ, CPLUS_PROOF="1"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("CALCULATOR_CLI", r.stdout)

    def test_tui_proof(self):
        ensure_built()
        r = subprocess.run([os.path.join(BIN, "calculator_tui")],
                           env=dict(os.environ, CPLUS_PROOF="1"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("CALCULATOR_TUI", r.stdout)

    def test_gui_proof(self):
        ensure_built()
        exe = os.path.join(BIN, "calculator_gui")
        if not os.path.exists(exe):
            self.skipTest("SDL3 missing; calculator_gui not built")
        r = subprocess.run([exe], cwd=PROJ,
                           env=dict(os.environ, GUI_PROOF="1", SDL_VIDEODRIVER="dummy"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("CALCULATOR_GUI", r.stdout)


if __name__ == "__main__":
    unittest.main()
