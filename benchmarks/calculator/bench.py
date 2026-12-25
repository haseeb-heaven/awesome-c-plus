#!/usr/bin/env python3
"""Benchmark for the calculator proof modes (CLI and GUI)."""
import os
import platform
import statistics
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "apps-desktop", "calculator")
BIN = os.path.join(PROJ, "bin")
REPEATS = int(os.environ.get("BENCH_REPEATS", "7"))


def timeit(exe, env):
    times = []
    for _ in range(REPEATS):
        t0 = time.perf_counter()
        subprocess.run([os.path.join(BIN, exe)], env=dict(os.environ, **env),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        times.append((time.perf_counter() - t0) * 1000.0)
    return times


def main():
    if not os.path.exists(os.path.join(BIN, "calculator_cli")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print(f"machine: {platform.node()} ({platform.system()} {platform.machine()})")
    for exe, env in (("calculator_cli", {"CPLUS_PROOF": "1"}),
                     ("calculator_gui", {"GUI_PROOF": "1", "SDL_VIDEODRIVER": "dummy"})):
        if not os.path.exists(os.path.join(BIN, exe)):
            print(f"{exe}: skipped (not built)")
            continue
        t = timeit(exe, env)
        print(f"{exe}: median {statistics.median(t):.2f} ms (min {min(t):.2f}, max {max(t):.2f})")


if __name__ == "__main__":
    main()
