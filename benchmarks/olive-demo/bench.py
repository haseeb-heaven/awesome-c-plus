#!/usr/bin/env python3
"""Benchmark for the olive.c still-frame renderers."""
import os
import platform
import statistics
import subprocess
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps-desktop", "olive-demo")
BIN = os.path.join(PROJ, "bin")
REPEATS = int(os.environ.get("BENCH_REPEATS", "5"))


def main():
    if not os.path.exists(os.path.join(BIN, "triangle_demo")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print(f"machine: {platform.node()} ({platform.system()} {platform.machine()})")
    with tempfile.TemporaryDirectory() as tmp:
        os.makedirs(os.path.join(tmp, "out"), exist_ok=True)
        for name in ("triangle_demo", "lines_demo", "text_demo", "squish_demo"):
            times = []
            for _ in range(REPEATS):
                t0 = time.perf_counter()
                subprocess.run([os.path.join(BIN, name)], cwd=tmp,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               check=True)
                times.append((time.perf_counter() - t0) * 1000.0)
            print(f"{name}: median {statistics.median(times):.2f} ms "
                  f"(min {min(times):.2f}, max {max(times):.2f})")


if __name__ == "__main__":
    main()
