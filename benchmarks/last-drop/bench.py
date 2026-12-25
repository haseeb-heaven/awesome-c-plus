#!/usr/bin/env python3
"""Benchmark last-drop: the deterministic bot playing the real loop (slingshot
pull/release on the heartbeat, kills spilling into the flood heightfield, surge,
three bosses) with the 960x600 software z-buffered 3D renderer and HUD."""
import json, os, platform, subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games", "last-drop", "bin", "last-drop")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games", "last-drop", "build.sh")], check=True)
    rows = []
    for n in (300, 600, 1200):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print(f"frames={n:5d}  {d['ms_per_frame']:.3f} ms/frame  {d['fps']:.1f} fps  hash={d['hash']}")
    print(json.dumps({"machine": platform.machine(), "system": platform.system(),
                      "render": "960x600 software z-buffered 3D renderer + blood flood heightfield + 3 bosses + bot",
                      "rows": rows}, indent=2))


if __name__ == "__main__":
    main()
