"""Compile the C API test program with the C compiler and run it."""
import os
import subprocess

from helpers import APP, BIN, ROOT, ensure_built

HERE = os.path.dirname(os.path.abspath(__file__))


def test_c_api_end_to_end(tmp_path):
    ensure_built()
    obj = os.path.join(APP, "bin", "csqlite.o")
    assert os.path.isfile(obj), "build.sh must produce bin/csqlite.o"
    runtime = os.environ.get("CSQLITE_CPLUS_RUNTIME") or os.path.expanduser(
        "~/.capy/work/cplus-sdk-0.4.0/lib/libcplus_runtime.a")
    if not os.path.isfile(runtime):
        import pytest
        pytest.skip("C+ runtime archive not found; set CSQLITE_CPLUS_RUNTIME")
    exe = tmp_path / "c_api_test"
    cmd = ["cc", "-I", os.path.join(APP, "src"), os.path.join(HERE, "c_api_test.c"), obj, runtime, "-o", str(exe)]
    p = subprocess.run(cmd, capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    db = str(tmp_path / "capi.db")
    p = subprocess.run([str(exe), db], capture_output=True, text=True)
    assert p.returncode == 0, p.stdout + p.stderr
    assert "0 failed" in p.stdout
