#!/usr/bin/env python3
"""Benchmark for doom-bloom: headless proof simulation tics/sec."""
import os
import platform
import re
import statistics
import subprocess
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "games-3d", "doom-bloom")
BIN = os.path.join(PROJ, "bin", "doom-bloom")
WAD = os.environ.get("DOOM_WAD", os.path.join(PROJ, "doom1.wad"))


def main():
    if not os.path.exists(WAD):
        print("doom1.wad not present; cannot run the deterministic proof")
        print("(shareware v1.9, MD5 f0cefca49926d00903cf57551d901abe, set DOOM_WAD)")
        return
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory() as tmp:
        shot = os.path.join(tmp, "shot.ppm")
        tps = []
        for _ in range(3):
            r = subprocess.run([BIN, "--proof", "--steps", "600", "--shot", shot],
                               env=dict(os.environ, DOOM_WAD=WAD),
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               text=True, check=True)
            m = re.search(r"tps=([0-9.]+)", r.stdout.strip().splitlines()[-1])
            if m:
                tps.append(float(m.group(1)))
        print(f"machine: {platform.node()} ({platform.system()} {platform.machine()})")
        print("tool: doom-bloom --proof --steps 600")
        print(f"runs: {len(tps)}")
        if tps:
            print(f"median: {statistics.median(tps):.1f} tics/sec")


if __name__ == "__main__":
    main()
