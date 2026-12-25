#!/usr/bin/env python3
"""Benchmark pacman: the deterministic scripted play (press Enter to leave the
attract screen, then hold left / up / right) with the full 672x864 software
renderer (double-line maze, procedural sprites, HUD) and no window."""
import json, os, platform, subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games", "pacman", "bin", "pacman")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games", "pacman", "build.sh")], check=True)
    rows = []
    for n in (300, 900, 1800, 3600):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print(f"frames={n:5d}  {d['ms_per_frame']:.3f} ms/frame  {d['fps']:.1f} fps  score={d['score']}  hash={d['hash']}")
    print(json.dumps({"machine": platform.machine(), "system": platform.system(),
                      "render": "672x864 software framebuffer (arcade 224x288 x3): maze bitmap blit + procedural sprites + HUD",
                      "rows": rows}, indent=2))


if __name__ == "__main__":
    main()
