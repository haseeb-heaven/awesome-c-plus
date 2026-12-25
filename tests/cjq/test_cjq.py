#!/usr/bin/env python3
"""pytest entry points for the C+ cjq port of Blood bjq (jq-compatible JSON filter engine).

suite.py    end-to-end CLI checks (stdout bytes + exit codes)
differential.py  byte-for-byte comparison against the Blood bjq binary
"""
import os
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cjq")
BIN = os.path.join(APP, "bin", "cjq")
SUITE = os.path.join(HERE, "suite.py")
DIFF = os.path.join(HERE, "differential.py")
BLOOD = os.path.expanduser("~/.capy/work/blood-bin/bjq-0.1.2/bjq")


def ensure_built():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)


def run_script(script, extra_env=None):
    ensure_built()
    env = dict(os.environ)
    env["CJQ_BIN"] = BIN
    if extra_env:
        env.update(extra_env)
    return subprocess.run([sys.executable, script], capture_output=True, text=True, env=env, cwd=ROOT)


def test_suite():
    p = run_script(SUITE)
    assert p.returncode == 0, p.stdout[-2000:] + p.stderr[-2000:]
    assert "0 failed" in p.stdout


@pytest.mark.skipif(not os.path.isfile(BLOOD), reason="Blood original not present")
def test_differential():
    p = run_script(DIFF, {"CJQ_BLOOD": BLOOD})
    assert p.returncode == 0, p.stdout[-2000:] + p.stderr[-2000:]
    assert "0 differed" in p.stdout
