#!/usr/bin/env python3
"""Benchmark pixel-studio: renders N frames headlessly (SDL_VIDEO_DRIVER=dummy,
vsync off) — the full three-pane workstation with a 16x16 pixel canvas, grid
overlay, live preview, palette and RGB sliders — and prints a Markdown table."""
import json
import os
import subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "apps", "pixel-studio", "bin", "pixel-studio")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "pixel-studio", "build.sh")], check=True)
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy")
    rows = []
    for n in (120, 300, 600):
        r = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, env=env, check=True)
        row = json.loads(r.stdout.strip().splitlines()[-1])
        rows.append(row)
    print("| Frames | Total | ms / frame | Frames per second |")
    print("| ---: | ---: | ---: | ---: |")
    for row in rows:
        total = row["ms_per_frame"] * row["frames"]
        print(f"| {row['frames']} | {total:.1f} ms | {row['ms_per_frame']:.3f} ms | {row['fps']:.0f} |")


if __name__ == "__main__":
    main()
