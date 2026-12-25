#!/usr/bin/env python3
"""pytest entry point for the shared cgrep / cfd / cdu end-to-end shell suite."""

import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SUITE = os.path.join(HERE, "run_cli_tests.sh")
TOOLS = ("cgrep", "cfd", "cdu")


def ensure_built():
    for tool in TOOLS:
        app = os.path.join(ROOT, "apps", tool)
        binary = os.path.join(app, "bin", tool)
        if not os.path.isfile(binary) or not os.access(binary, os.X_OK):
            subprocess.run(["bash", os.path.join(app, "build.sh")], check=True)


def test_cli_ports_suite():
    ensure_built()
    p = subprocess.run(["sh", SUITE], capture_output=True, text=True, cwd=ROOT)
    assert p.returncode == 0, p.stdout[-2000:] + p.stderr[-2000:]
    last = [l for l in p.stdout.strip().splitlines() if l.startswith("CLI_TOOL_TESTS")][-1]
    _, total, passed, failed = last.split()
    assert int(failed) == 0, last
    assert int(total) == int(passed) and int(total) > 0, last
