#!/usr/bin/env python3
"""Benchmark the C+ language demos against plain-C baselines.

Workloads (each run as a separate process, median of several runs):
  bounds_sum   C+ managed array with runtime bounds checks vs malloc'd C loop
  alloc_churn  C+ managed allocation + automatic release vs malloc/free
  guard_mutex  C+ RAII lock guard around 3 threads vs manual pthread mutex
  class        C+ class methods lowered to functions vs plain C struct helpers
  startup      median wall time of each demo binary (demos/A_hello .. P_*)

Usage: python3 benchmarks/demos/bench.py [--runs N] [--startup-runs N]
"""
import argparse
import os
import platform
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
DEMOS = ROOT / "apps" / "demos"
SRC = HERE / "src"
BIN = HERE / "bin"

DEMO_NAMES = [
    "A_hello", "C_resource", "D_class", "E_networking", "F_concurrency",
    "G_borrow", "H_allocation_borrow", "I_raii_safe", "J_modern_io",
    "K_state_class", "L_class_lifecycle", "M_default_args", "N_range_for",
    "O_extensions", "P_std_library",
]

CPLUS_BENCHES = [
    ("bounds_sum", "bench_bounds_sum.cp", "baseline_bounds_sum.c", []),
    ("alloc_churn", "bench_alloc_churn.cp", "baseline_alloc_churn.c", []),
    ("guard_mutex", "bench_guard_mutex.c", "baseline_guard_mutex.c", ["-pthread"]),
    ("class", "bench_class.cp", "baseline_class.c", []),
]


def resolve_cplus():
    env = os.environ.get("CPLUS")
    if env:
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"
    if sdk.exists():
        return str(sdk)
    found = shutil.which("c+")
    if found:
        return found
    sys.exit("error: C+ compiler not found; set CPLUS")


def resolve_cc():
    for candidate in (os.environ.get("CC"), "cc", "clang"):
        if candidate and shutil.which(candidate):
            return candidate
    sys.exit("error: no C compiler found")


def build():
    BIN.mkdir(parents=True, exist_ok=True)
    cplus = resolve_cplus()
    cc = resolve_cc()
    for name, cp_src, c_src, cflags in CPLUS_BENCHES:
        subprocess.run(
            [cplus, "build", str(SRC / cp_src), "--release", "-o", str(BIN / f"{name}.cplus")],
            check=True, capture_output=True, timeout=600,
        )
        subprocess.run(
            [cc, "-O2", str(SRC / c_src), *cflags, "-o", str(BIN / f"{name}.baseline")],
            check=True, capture_output=True, timeout=600,
        )
    subprocess.run(
        ["bash", str(DEMOS / "build.sh"), "--release"],
        cwd=DEMOS, check=True, capture_output=True, timeout=600,
    )


def time_process(cmd, runs, stdin=None):
    times = []
    out = None
    for _ in range(runs):
        start = time.perf_counter()
        if stdin is not None:
            with open(stdin, "rb") as f:
                proc = subprocess.run(cmd, stdin=f, capture_output=True, timeout=300)
        else:
            proc = subprocess.run(cmd, capture_output=True, timeout=300)
        elapsed = time.perf_counter() - start
        if proc.returncode != 0:
            raise RuntimeError(
                f"{cmd} failed ({proc.returncode}): {proc.stderr.decode(errors='replace')}"
            )
        out = proc.stdout
        times.append(elapsed)
    return statistics.median(times), out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--startup-runs", type=int, default=15)
    args = parser.parse_args()

    build()

    print("C+ demos benchmark")
    print(f"Machine: {platform.node()} | {platform.system()} {platform.machine()} | "
          f"Python {platform.python_version()}")
    print(f"Runs per measurement: {args.runs} (median) for benchmarks, "
          f"{args.startup_runs} for demo startup")
    print()

    print(f"{'benchmark':<14} {'C+ (ms)':>10} {'plain C (ms)':>13} {'C+ / C':>8}  outputs")
    print("-" * 62)
    for name, _, _, _ in CPLUS_BENCHES:
        cp_bin = BIN / f"{name}.cplus"
        c_bin = BIN / f"{name}.baseline"
        cp_ms, cp_out = time_process([str(cp_bin)], args.runs)
        c_ms, c_out = time_process([str(c_bin)], args.runs)
        match = "match" if cp_out == c_out else f"DIFF ({cp_out!r} vs {c_out!r})"
        print(f"{name:<14} {cp_ms * 1000:>10.2f} {c_ms * 1000:>13.2f} "
              f"{cp_ms / c_ms:>7.2f}x  {match}")

    print()
    print(f"{'demo':<22} {'median (ms)':>12}")
    print("-" * 36)
    for name in DEMO_NAMES:
        stdin = DEMOS / f"{name}.stdin"
        ms, _ = time_process(
            [str(DEMOS / "bin" / name)], args.startup_runs,
            stdin=stdin if stdin.exists() else None,
        )
        print(f"{name:<22} {ms * 1000:>12.2f}")


if __name__ == "__main__":
    main()
