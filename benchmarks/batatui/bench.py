#!/usr/bin/env python3
"""Benchmark batatui's render + ANSI diff writer against a full-redraw baseline.

Both paths run inside the C+ binary (`batatui bench`): each simulated frame
builds the dashboard widgets into a cell buffer, then either diffs it against
the previous frame (what the live demo does) or emits the whole buffer (the
naive redraw baseline). The Python driver just runs it at several terminal
sizes and writes results.md.

Usage: python3 benchmarks/batatui/bench.py [--frames N] [--write]
"""
import argparse
import json
import os
import platform
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROJ = os.path.join(ROOT, "cli-devtools", "batatui")
BIN = os.path.join(PROJ, "bin", "batatui")
RESULTS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "results.md")

SIZES = [(80, 24), (120, 40), (200, 60)]
FRAMES = 2000


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run_bench(frames, w, h):
    out = subprocess.run([BIN, "bench", "--frames", str(frames), "--width", str(w),
                          "--height", str(h)], capture_output=True, text=True, check=True).stdout
    return json.loads(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--frames", type=int, default=FRAMES)
    ap.add_argument("--write", action="store_true", help="rewrite results.md")
    args = ap.parse_args()
    ensure_built()

    rows = []
    for w, h in SIZES:
        r = run_bench(args.frames, w, h)
        rows.append(r)
        print(f"{w}x{h}: diff {r['diff_fps']:.1f} fps ({r['diff_bytes']/1e6:.2f} MB), "
              f"full {r['full_fps']:.1f} fps ({r['full_bytes']/1e6:.2f} MB), "
              f"byte ratio {r['byte_ratio']:.3f}, speedup {r['speedup']:.2f}x")

    md = []
    md.append("# batatui benchmark results\n")
    md.append(f"Measured on this machine: {platform.processor() or platform.machine()}, "
              f"macOS {platform.mac_ver()[0]}, C+ 0.3.3-alpha release build.\n")
    md.append(f"Each run renders {args.frames} simulated dashboard frames at the given terminal "
              "size into the flat cell arena. **diff** is the ANSI diff writer (only changed "
              "cells are emitted, what the live demo uses); **full** is the naive baseline that "
              "re-emits every cell each frame.\n")
    md.append("| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |")
    md.append("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for r in rows:
        md.append(
            f"| {r['width']}x{r['height']} | {r['frames']} | {r['diff_fps']:.1f} | "
            f"{r['full_fps']:.1f} | {r['speedup']:.2f}x | "
            f"{r['diff_bytes']/r['frames']:.0f} | {r['full_bytes']/r['frames']:.0f} | "
            f"{r['byte_ratio']:.3f} |")
    md.append("")
    md.append("Reproduce with `python3 benchmarks/batatui/bench.py --write`.")
    md.append("")
    text = "\n".join(md)
    if args.write:
        with open(RESULTS, "w") as f:
            f.write(text)
        print(f"wrote {RESULTS}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
