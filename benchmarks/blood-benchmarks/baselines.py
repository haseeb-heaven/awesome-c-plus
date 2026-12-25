#!/usr/bin/env python3
"""Measure the original C rivals on this machine for same-hardware context.

Needs a shallow clone of anomalyco/blood-benchmarks and, for the JSON row, a
yyjson 0.13.0 harness built from the repository's benches/json/c/yyjson_bench.c
(plus yyjson.c/h). Builds the CLBG C kernels and the rapidhash C driver with
clang -O3 and times them the same way bench.py does.

Usage:
    python3 baselines.py --bench-orig ~/.capy/work/blood-bench-orig \
        [--yyjson-bin /path/to/yyjson-bench] [--reps 5]
"""
import argparse
import os
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data")


def run(cmd):
    t0 = time.perf_counter()
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    _, status, ru = os.wait4(p.pid, 0)
    if status != 0:
        raise RuntimeError(f"failed: {cmd}")
    wall = time.perf_counter() - t0
    rss = ru.ru_maxrss * (1024 if sys.platform != "darwin" else 1)
    return wall, rss / (1024 * 1024)


def measure(name, cmd, reps):
    run(cmd)
    walls, rsss = [], []
    for _ in range(reps):
        w, r = run(cmd)
        walls.append(w * 1000)
        rsss.append(r)
    print(f"{name:<28} median {statistics.median(walls):9.2f} ms   "
          f"min {min(walls):9.2f} ms   rss {max(rsss):6.2f} MiB", flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bench-orig", required=True)
    ap.add_argument("--yyjson-bin", default="")
    ap.add_argument("--reps", type=int, default=5)
    args = ap.parse_args()
    orig = os.path.abspath(args.bench_orig)
    cc = os.environ.get("CC", "clang")
    out = tempfile.mkdtemp(prefix="bb-cbase-")

    for k in ["nbody", "spectral-norm", "fannkuch-redux", "mandelbrot", "binary-trees"]:
        src = os.path.join(orig, "benches/clbg-kernels", k, "c/main.c")
        subprocess.run([cc, "-O3", "-w", src, "-lm", "-o", os.path.join(out, k)], check=True)
    subprocess.run([cc, "-O3", "-w",
                    os.path.join(orig, "benches/smhasher3-hash/c/main.c"),
                    "-I", os.path.join(orig, "benches/smhasher3-hash/c"),
                    "-o", os.path.join(out, "rapidhash_c")], check=True)

    cases = [
        ("clbg/nbody", [os.path.join(out, "nbody"), "5000000"]),
        ("clbg/spectral-norm", [os.path.join(out, "spectral-norm"), "2500"]),
        ("clbg/fannkuch-redux", [os.path.join(out, "fannkuch-redux"), "10"]),
        ("clbg/mandelbrot", [os.path.join(out, "mandelbrot"), "4000"]),
        ("clbg/binary-trees", [os.path.join(out, "binary-trees"), "16"]),
        ("smhasher3-hash/16b", [os.path.join(out, "rapidhash_c"), "bench", "16", "40000000"]),
        ("smhasher3-hash/64b", [os.path.join(out, "rapidhash_c"), "bench", "64", "20000000"]),
        ("smhasher3-hash/256b", [os.path.join(out, "rapidhash_c"), "bench", "256", "15000000"]),
        ("smhasher3-hash/64mib", [os.path.join(out, "rapidhash_c"), "bench", "67108864", "128"]),
    ]
    if args.yyjson_bin:
        y = args.yyjson_bin
        cases += [
            ("json/dom-twitter", [y, "dom", os.path.join(DATA, "twitter.json"), "80"]),
            ("json/dom-citm_catalog", [y, "dom", os.path.join(DATA, "citm_catalog.json"), "30"]),
            ("json/dom-canada", [y, "dom", os.path.join(DATA, "canada.json"), "20"]),
            ("json/dom-gsoc-2018", [y, "dom", os.path.join(DATA, "gsoc-2018.json"), "20"]),
        ]
    for name, cmd in cases:
        measure(name, cmd, args.reps)


if __name__ == "__main__":
    main()
