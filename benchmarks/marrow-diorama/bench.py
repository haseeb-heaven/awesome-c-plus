#!/usr/bin/env python3
"""Benchmark marrow-diorama: voxel DDA raytrace (480x300 -> 960x600) + chunk mesher."""
import json, os, platform, subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games-3d", "marrow-diorama", "bin", "marrow-diorama")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games-3d", "marrow-diorama", "build.sh")], check=True)
    rows = []
    for n in (120, 300, 600):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print(f"frames={n:5d}  {d['ms_per_frame']:.2f} ms/frame  {d['fps']:.1f} fps  "
              f"mesh {d['mesh_ms_per_world']:.2f} ms/world (8 chunks)  faces={d['faces']}")
    print(json.dumps({"machine": platform.machine(), "system": platform.system(),
                      "resolution": "480x300 raytrace upscaled 2x to 960x600", "rows": rows}, indent=2))


if __name__ == "__main__":
    main()
