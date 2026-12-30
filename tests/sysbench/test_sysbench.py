#!/usr/bin/env python3
"""End-to-end tests for the Modern C+ sysbench port of Goose sysbench."""
import json
import os
import re
import subprocess

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "sysbench")
BIN = os.path.join(APP, "bin", "sysbench")
GOOSE = os.path.expanduser("~/.capy/work/goose-bins/sysbench-macos-arm64")
ANSI_RE = re.compile(r"\x1b\[[0-9;]*m")


@pytest.fixture(scope="session")
def binary():
    if not os.path.isfile(BIN) or not os.access(BIN, os.X_OK):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True)
    return BIN


def run(*args):
    return subprocess.run([BIN, *args], capture_output=True)


def test_help(binary):
    p = run("--help")
    assert p.returncode == 0
    assert p.stdout.decode() == (
        "sysbench - Native Goose CPU & Memory Micro-Benchmark Suite\n\n\n"
        "Usage: sysbench [--quick] [--json] [--no-color] [--test] [--help]\n\n"
    )
    assert run("-h").stdout == p.stdout


def test_self_test(binary):
    p = run("--test")
    assert p.returncode == 0
    assert p.stdout.decode() == "PASS sysbench (4/4 micro-benchmarks verified)\n\n"


def test_quick_json(binary):
    p = run("--quick", "--json")
    assert p.returncode == 0
    assert "\x1b" not in p.stdout.decode()
    data = json.loads(p.stdout.decode())
    assert data["mode"] == "quick"
    names = [r["name"] for r in data["results"]]
    assert names == ["Prime Sieve (200K)", "Mandelbrot (256x256)", "Quicksort (50K i64)",
                     "Mem Hash (2 MB)"]
    units = [r["unit"] for r in data["results"]]
    assert units == ["M nums/s", "M iter/s", "M keys/s", "MB/s"]
    for r in data["results"]:
        assert r["elapsed_ms"] >= 0
        assert r["rate"] > 0
        assert set(r) == {"name", "elapsed_ms", "rate", "unit"}


def test_full_json(binary):
    p = run("--json")
    assert p.returncode == 0
    data = json.loads(p.stdout.decode())
    assert data["mode"] == "full"
    names = [r["name"] for r in data["results"]]
    assert names == ["Prime Sieve (2000K)", "Mandelbrot (512x512)", "Quicksort (250K i64)",
                     "Mem Hash (8 MB)"]


def test_quick_text_report(binary):
    p = run("--quick", "--no-color")
    assert p.returncode == 0
    out = p.stdout.decode()
    assert "\x1b" not in out
    assert out.startswith("=== Goose Native SysBench (Quick Suite) ===\n\n")
    assert "Workload                  Time (ms)   Throughput          Profile" in out
    assert "-" * 70 in out
    for name in ["Prime Sieve (200K)", "Mandelbrot (256x256)", "Quicksort (50K i64)",
                 "Mem Hash (2 MB)"]:
        assert name in out
    assert "M nums/s" in out and "M iter/s" in out and "M keys/s" in out and "MB/s" in out
    assert out.count("█") + out.count("░") == 4 * 18
    assert "Total elapsed: " in out and " ms   All mathematical invariants verified.\n" in out
    assert re.search(r"Total elapsed: \d+\.\d ms", out)


def test_color_report(binary):
    p = run("--quick")
    assert p.returncode == 0
    out = p.stdout.decode()
    assert "\x1b[1;38;2;110;210;255m=== Goose Native SysBench (Quick Suite) ===\x1b[0m" in out
    assert "\x1b[38;2;80;220;180m" in out
    assert "\x1b[38;2;70;80;100m" in out
    assert "\x1b[1;38;2;255;210;90m" in out
    assert out.count("█") + out.count("░") == 4 * 18


def test_flags_combined(binary):
    p = run("-q", "--json")
    assert p.returncode == 0
    assert json.loads(p.stdout.decode())["mode"] == "quick"
    p = run("--no-color", "--json")
    assert p.returncode == 0
    assert json.loads(p.stdout.decode())["mode"] == "full"


@pytest.mark.skipif(not os.path.isfile(GOOSE), reason="Goose original binary not present")
def test_differential_shape_against_goose(binary):
    def norm(s):
        s = ANSI_RE.sub("", s)
        s = re.sub(r"\d+\.\d+", "N", s)
        s = re.sub(r"[█░]+", "BAR", s)
        s = re.sub(r"N +", "N ", s)
        return s

    a = subprocess.run([BIN, "--quick", "--no-color"], capture_output=True, text=True)
    b = subprocess.run([GOOSE, "--quick", "--no-color"], capture_output=True, text=True)
    assert a.returncode == b.returncode == 0
    assert norm(a.stdout) == norm(b.stdout)
    assert subprocess.run([BIN, "--help"], capture_output=True).stdout == \
        subprocess.run([GOOSE, "--help"], capture_output=True).stdout
    assert subprocess.run([BIN, "--test"], capture_output=True).stdout == \
        subprocess.run([GOOSE, "--test"], capture_output=True).stdout
