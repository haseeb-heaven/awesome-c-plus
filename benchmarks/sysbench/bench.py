#!/usr/bin/env python3
"""Benchmark the C+ sysbench port against the Goose sysbench original.

Runs `--quick --json` seven times per binary and reports the median in-app
elapsed time per micro-benchmark, end-to-end process wall time, and binary
size. Both binaries execute the same deterministic workloads.
"""
import json
import os
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CPLUS = os.environ.get("SYSBENCH_BIN", os.path.join(ROOT, "apps", "sysbench", "bin", "sysbench"))
GOOSE = os.environ.get("SYSBENCH_GOOSE", os.path.expanduser("~/.capy/work/goose-bins/sysbench-macos-arm64"))
RUNS = 7


def ensure_binaries():
    if not os.path.isfile(CPLUS):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "sysbench", "build.sh")], check=True)
    if not os.path.isfile(GOOSE):
        sys.exit("Goose sysbench original not found: " + GOOSE)


def sample(binary):
    wall = []
    per = {}
    for _ in range(RUNS):
        t0 = time.perf_counter()
        p = subprocess.run([binary, "--quick", "--json"], capture_output=True, text=True)
        wall.append((time.perf_counter() - t0) * 1000.0)
        if p.returncode != 0:
            raise SystemExit("benchmark run failed: " + binary + "\n" + p.stderr)
        data = json.loads(p.stdout)
        for r in data["results"]:
            per.setdefault(r["name"], []).append(r["elapsed_ms"])
    return statistics.median(wall), {k: statistics.median(v) for k, v in per.items()}


def main():
    ensure_binaries()
    gwall, gper = sample(GOOSE)
    cwall, cper = sample(CPLUS)
    print(f"sysbench benchmark ({os.uname().sysname} {os.uname().machine}), median of {RUNS} --quick runs")
    print(f"{'workload':<24} {'Goose (ms)':>12} {'C+ (ms)':>10} {'C+/Goose':>10}")
    for name in gper:
        g = gper[name]
        c = cper.get(name, float("nan"))
        ratio = c / g if g > 0 else float("nan")
        print(f"{name:<24} {g:>12.2f} {c:>10.2f} {ratio:>9.2f}x")
    ratio = cwall / gwall if gwall > 0 else float("nan")
    print(f"{'end-to-end process':<24} {gwall:>12.2f} {cwall:>10.2f} {ratio:>9.2f}x")
    gsize = os.path.getsize(GOOSE)
    csize = os.path.getsize(CPLUS)
    print(f"\nbinary size: Goose {gsize} bytes, C+ {csize} bytes ({csize / gsize:.2f}x)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
