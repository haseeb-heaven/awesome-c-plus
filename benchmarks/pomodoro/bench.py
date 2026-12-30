#!/usr/bin/env python3
"""Benchmark pomodoro: renders N frames headlessly (SDL_VIDEO_DRIVER=dummy,
vsync off) including the anti-aliased progress ring, and prints a Markdown table."""
import json
import os
import subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "apps", "pomodoro", "bin", "pomodoro")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "pomodoro", "build.sh")], check=True)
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
