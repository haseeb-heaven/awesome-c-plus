#!/usr/bin/env python3
"""pytest entry points for the C+ cfd port of Blood bfd (fd-compatible file finder).

The end-to-end cases live in tests/cli-ports/run_cli_tests.sh (shared by the
three search/traversal ports); ONLY=cfd selects this tool's cases.
"""
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cfd")
BIN = os.path.join(APP, "bin", "cfd")
SUITE = os.path.join(ROOT, "tests", "cli-ports", "run_cli_tests.sh")


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)


def run_suite(only):
    ensure_built()
    env = dict(os.environ)
    # only the binaries this tool's cases need must exist for the shared suite
    if only:
        env["ONLY"] = only
    return subprocess.run(["sh", SUITE], capture_output=True, text=True, env=env, cwd=ROOT)


def test_e2e_suite():
    p = run_suite("cfd")
    assert p.returncode == 0, p.stdout[-2000:] + p.stderr[-2000:]
    last = [l for l in p.stdout.strip().splitlines() if l.startswith("CLI_TOOL_TESTS")][-1]
    _, total, passed, failed = last.split()
    assert int(failed) == 0, last
    assert int(total) == int(passed) and int(total) > 0, last


def test_version():
    ensure_built()
    p = subprocess.run([BIN, "--version"], capture_output=True, text=True)
    assert p.returncode == 0
    assert "bfd" in p.stdout and "(C+ port)" in p.stdout
