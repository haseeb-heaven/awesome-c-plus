#!/usr/bin/env python3
"""Benchmark for cgrep: times the real binary over a deterministic input.

Run from this folder: python3 bench.py
"""
import hashlib
import os
import platform
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "cli-devtools", "cgrep")
BIN = os.path.join(PROJ, "bin", "cgrep")
REPEATS = int(os.environ.get("BENCH_REPEATS", "7"))


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def setup(tmp):
    global ARGS, TREE
    TREE = os.path.join(tmp, "tree")
    for d in range(12):
        ddir = os.path.join(TREE, f"d{d:02d}")
        os.makedirs(ddir)
        for i in range(12):
            lines = []
            for n in range(420):
                marker = "needle_7f3a" if n % 37 == 0 else "hay"
                lines.append(f"row {n} {marker} d{d:02d} file_{d:02d}_{i:03d}\n")
            ext = ("log", "md", "txt")[i % 3]
            with open(os.path.join(ddir, f"file_{d:02d}_{i:03d}.{ext}"), "w") as f:
                f.writelines(lines)

    ARGS = [BIN, "--no-heading", "-n", "-F", "needle_7f3a", TREE]


def run_once(tmp):
    r = subprocess.run(ARGS, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
    return r.stdout

def main():
    ensure_built()
    with tempfile.TemporaryDirectory() as tmp:
        setup(tmp)
        out = run_once(tmp)
        for _ in range(2):
            run_once(tmp)
        times = []
        digest = None
        for _ in range(REPEATS):
            t0 = time.perf_counter()
            data = run_once(tmp)
            times.append((time.perf_counter() - t0) * 1000.0)
            digest = hashlib.sha256(data).hexdigest()
        print(f"machine: {platform.node()} ({platform.system()} {platform.machine()})")
        print(f"tool: cgrep binary={os.path.relpath(BIN, ROOT)}")
        print(f"repeats: {REPEATS}")
        print(f"min: {min(times):.2f} ms")
        print(f"median: {statistics.median(times):.2f} ms")
        print(f"max: {max(times):.2f} ms")
        print(f"output bytes: {len(out)}")
        print(f"output sha256: {digest}")


if __name__ == "__main__":
    main()
