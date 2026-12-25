#!/usr/bin/env python3
"""Benchmark last-drop: deterministic 960x600 raycaster + boss simulation."""
import json, os, platform, subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games-3d", "last-drop", "bin", "last-drop")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games-3d", "last-drop", "build.sh")], check=True)
    rows = []
    for n in (300, 600, 1200):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print(f"frames={n:5d}  {d['ms_per_frame']:.3f} ms/frame  {d['fps']:.1f} fps  hash={d['hash']}")
    print(json.dumps({"machine": platform.machine(), "system": platform.system(),
                      "render": "960x600 software raycaster + 3-boss simulation", "rows": rows}, indent=2))


if __name__ == "__main__":
    main()
