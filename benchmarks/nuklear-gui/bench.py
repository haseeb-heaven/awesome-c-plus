#!/usr/bin/env python3
"""Benchmark for nuklear-gui: GUI_PROOF=1 SDL dummy run."""
import os
import platform
import statistics
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps-desktop", "nuklear-gui")
BIN = os.path.join(PROJ, "bin", 'nuklear-gui')
REPEATS = int(os.environ.get("BENCH_REPEATS", "5"))


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    env = dict(os.environ, **{'GUI_PROOF': '1', 'SDL_VIDEODRIVER': 'dummy'})
    times = []
    for _ in range(REPEATS):
        t0 = time.perf_counter()
        subprocess.run([BIN], cwd=PROJ, env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, check=True, timeout=120)
        times.append((time.perf_counter() - t0) * 1000.0)
    print(f"machine: {platform.node()} ({platform.system()} {platform.machine()})")
    print(f"tool: nuklear-gui (GUI_PROOF=1 SDL dummy run)")
    print(f"repeats: {REPEATS}")
    print(f"min: {min(times):.2f} ms")
    print(f"median: {statistics.median(times):.2f} ms")
    print(f"max: {max(times):.2f} ms")


if __name__ == "__main__":
    main()
