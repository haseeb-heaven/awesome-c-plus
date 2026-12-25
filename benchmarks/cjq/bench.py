#!/usr/bin/env python3
"""Benchmark for cjq: times the real binary over a deterministic input.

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
PROJ = os.path.join(ROOT, "cli-devtools", "cjq")
BIN = os.path.join(PROJ, "bin", "cjq")
REPEATS = int(os.environ.get("BENCH_REPEATS", "7"))


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def setup(tmp):
    global ARGS
    import json
    path = os.path.join(tmp, "data.json")
    with open(path, "w") as f:
        json.dump([{"id": i, "name": f"n{i}", "score": i % 100, "active": i % 2 == 0}
                   for i in range(5000)], f)
    ARGS = [BIN, "-c", ".[] | select(.score >= 90) | {id, name}", path]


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
        print(f"tool: cjq binary={os.path.relpath(BIN, ROOT)}")
        print(f"repeats: {REPEATS}")
        print(f"min: {min(times):.2f} ms")
        print(f"median: {statistics.median(times):.2f} ms")
        print(f"max: {max(times):.2f} ms")
        print(f"output bytes: {len(out)}")
        print(f"output sha256: {digest}")


if __name__ == "__main__":
    main()
