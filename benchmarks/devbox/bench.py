#!/usr/bin/env python3
"""Benchmark the C+ devbox port against the Goose devbox original.

Workloads: `stats` on a generated 256 KiB corpus, base64 encode of a 512-byte
payload, and `uuid -n 100`. Medians over 15 end-to-end process runs.
"""
import os
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CPLUS = os.environ.get("DEVBOX_BIN", os.path.join(ROOT, "apps", "devbox", "bin", "devbox"))
GOOSE = os.environ.get("DEVBOX_GOOSE", os.path.expanduser("~/.capy/work/goose-bins/devbox-macos-arm64"))
RUNS = 15


def ensure_binaries():
    if not os.path.isfile(CPLUS):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "devbox", "build.sh")], check=True)
    if not os.path.isfile(GOOSE):
        sys.exit("Goose devbox original not found: " + GOOSE)


def median_wall(cmd, runs=RUNS):
    samples = []
    for _ in range(runs):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        samples.append((time.perf_counter() - t0) * 1000.0)
        if p.returncode != 0:
            raise SystemExit("command failed: " + " ".join(cmd))
    return statistics.median(samples)


def main():
    ensure_binaries()
    with tempfile.TemporaryDirectory() as td:
        corpus = os.path.join(td, "corpus.txt")
        chunk = ("The quick brown fox jumps over the lazy goose 0123456789\n" * 4)
        with open(corpus, "w") as fh:
            for _ in range(1024):  # ~256 KiB
                fh.write(chunk)
        payload = "Heaven Goose " * 42
        workloads = [
            ("stats (256 KiB file)", ["--no-color", "stats", corpus]),
            ("b64 encode (512 B)", ["--no-color", "b64", "encode", payload]),
            ("uuid --v4 -n 100", ["--no-color", "uuid", "-n", "100"]),
            ("devbox --test", ["--test"]),
        ]
        print(f"devbox benchmark ({os.uname().sysname} {os.uname().machine}), median of {RUNS} runs")
        print(f"{'workload':<26} {'Goose (ms)':>12} {'C+ (ms)':>10} {'C+/Goose':>10}")
        ratios = []
        for name, args in workloads:
            g = median_wall([GOOSE, *args])
            c = median_wall([CPLUS, *args])
            ratio = c / g if g > 0 else float("nan")
            ratios.append(ratio)
            print(f"{name:<26} {g:>12.2f} {c:>10.2f} {ratio:>9.2f}x")
        gsize = os.path.getsize(GOOSE)
        csize = os.path.getsize(CPLUS)
        print(f"\nbinary size: Goose {gsize} bytes, C+ {csize} bytes ({csize / gsize:.2f}x)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
