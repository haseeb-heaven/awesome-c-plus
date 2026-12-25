#!/usr/bin/env python3
"""Benchmark doom-cplus: frames/sec of the deterministic software raycaster (960x600)."""
import json, os, platform, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games-3d", "doom-cplus", "bin", "doom-cplus")
FRAMES = [300, 600, 1200]

def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games-3d", "doom-cplus", "build.sh")], check=True)
    rows = []
    for n in FRAMES:
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print(f"frames={n:5d}  {d['ms_per_frame']:.3f} ms/frame  {d['fps']:.1f} fps  hash={d['hash']}")
    res = {"machine": platform.machine(), "system": platform.system(), "render": "960x600 software raycaster",
           "rows": rows}
    print(json.dumps(res, indent=2))

if __name__ == "__main__":
    main()
