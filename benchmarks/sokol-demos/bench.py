#!/usr/bin/env python3
"""Benchmark for the sokol OpenGL demos."""
import os
import platform
import statistics
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "games-3d", "sokol-demos")
BIN = os.path.join(PROJ, "bin")
REPEATS = int(os.environ.get("BENCH_REPEATS", "5"))


def main():
    if not os.path.exists(os.path.join(BIN, "triangle")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print(f"machine: {platform.node()} ({platform.system()} {platform.machine()})")
    for demo in ("triangle", "cube"):
        times = []
        for _ in range(REPEATS):
            t0 = time.perf_counter()
            subprocess.run([os.path.join(BIN, demo)], cwd=PROJ,
                           env=dict(os.environ, SOKOL_PROOF="1"),
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
            times.append((time.perf_counter() - t0) * 1000.0)
        print(f"{demo}: median {statistics.median(times):.2f} ms "
              f"(min {min(times):.2f}, max {max(times):.2f})")


if __name__ == "__main__":
    main()
