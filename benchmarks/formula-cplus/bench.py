#!/usr/bin/env python3
"""Benchmark formula-cplus: 20-car SoA physics + top-down track render, 960x600."""
import json, os, platform, subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games-3d", "formula-cplus", "bin", "formula-cplus")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games-3d", "formula-cplus", "build.sh")], check=True)
    rows = []
    for n in (300, 600, 1200):
        out = subprocess.run([BIN, "--bench", str(n), "--circuit", "0"], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print(f"frames={n:5d}  {d['ms_per_frame']:.3f} ms/frame  {d['fps']:.1f} fps  "
              f"{d['car_steps_per_sec']:,.0f} car-steps/s  hash={d['hash']}")
    print(json.dumps({"machine": platform.machine(), "system": platform.system(),
                      "cars": 20, "circuit": "APEX RING", "rows": rows}, indent=2))


if __name__ == "__main__":
    main()
