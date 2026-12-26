#!/usr/bin/env python3
"""pytest entry point for cedit (FullBleed-style Markdown editor in Modern C+).

Runs tests/cedit/run_tests.sh: the headless core unit tests, the SDL3 build,
the dummy-video proof run (typing, find/replace with match-case, slash
commands, undo/redo, toggles), HTML export checks, BMP screenshots and the
untrusted-markup export.
"""
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SUITE = os.path.join(HERE, "run_tests.sh")


def run_suite():
    return subprocess.run(["bash", SUITE], capture_output=True, text=True, cwd=ROOT, timeout=600)


def test_core_and_gui_suite():
    p = run_suite()
    assert p.returncode == 0, p.stdout[-4000:] + p.stderr[-4000:]
    assert "CEDIT_TESTS passed=" in p.stdout
    assert "failed=0" in p.stdout
    if "CEDIT_CORE_TESTS" not in p.stdout:
        raise AssertionError("core tests did not run:\n" + p.stdout[-2000:])
