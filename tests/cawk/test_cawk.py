#!/usr/bin/env python3
"""pytest entry points for the C+ cawk port of Blood bawk (POSIX awk interpreter).

suite.py    end-to-end CLI checks (stdout bytes + exit codes)
differential.py  byte-for-byte comparison against the Blood bawk binary
"""
import os
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cawk")
BIN = os.path.join(APP, "bin", "cawk")
SUITE = os.path.join(HERE, "suite.py")
DIFF = os.path.join(HERE, "differential.py")
BLOOD = os.path.expanduser("~/.capy/work/blood-bin/bawk-0.1.3/bawk")


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)


def run_script(script, extra_env=None):
    ensure_built()
    env = dict(os.environ)
    env["CAWK_BIN"] = BIN
    if extra_env:
        env.update(extra_env)
    return subprocess.run([sys.executable, script], capture_output=True, text=True, env=env, cwd=ROOT)


def test_suite():
    p = run_script(SUITE)
    assert p.returncode == 0, p.stdout[-2000:] + p.stderr[-2000:]
    assert "0 failed" in p.stdout


@pytest.mark.skipif(not os.path.isfile(BLOOD), reason="Blood original not present")
def test_differential():
    p = run_script(DIFF, {"CAWK_BLOOD": BLOOD})
    assert p.returncode == 0, p.stdout[-2000:] + p.stderr[-2000:]
    assert "0 differed" in p.stdout
