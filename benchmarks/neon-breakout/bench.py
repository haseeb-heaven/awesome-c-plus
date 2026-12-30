#!/usr/bin/env python3
"""Benchmark neon-breakout: deterministic demo play (seed 777) rendered by the
800x600 software framebuffer with no window (`neon-breakout --bench N`)."""
import json
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games", "neon-breakout", "bin", "neon-breakout")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games", "neon-breakout", "build.sh")], check=True)
    rows = []
    for n in (300, 900, 1800, 3600):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print("frames=%5d  %.3f ms/frame  %.1f fps  hash=%s" % (n, d["ms_per_frame"], d["fps"], d["hash"]))
    md = []
    md.append("# neon-breakout benchmark results\n")
    md.append("Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary "
              "(`c+ --release --sanitize=none`), headless mode `--bench N`: fixed 1/60 s steps of the "
              "deterministic demo game (seed 777: the pre-cleared pocket + aimed ball of the original's "
              "`--demo`, the AI paddle tracking the ball) with the full 800x600 software renderer "
              "(background grid, arena walls, 6x10 bricks with rims, alpha-blended sparks, 10-frame ball "
              "trail, paddle and HUD), no window.\n")
    md.append("Run `python3 benchmarks/neon-breakout/bench.py` to reproduce.\n")
    md.append("| Frames | ms / frame | Frames per second | Frame hash | Score | Level | Bricks left |")
    md.append("| ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for d in rows:
        md.append("| %d | %.3f | %.1f | `%s` | %d | %d | %d |" % (
            d["frames"], d["ms_per_frame"], d["fps"], d["hash"], d["score"], d["level"], d["bricks"]))
    md.append("")
    md.append("The timing covers simulation + software rendering per frame. The demo script is fixed, so "
              "the frame hash is identical across runs of the same frame count (asserted by "
              "`tests/neon-breakout/`). No external baseline is quoted: the Goose original is a GPU "
              "(sokol_gfx) window app whose `--screenshot` path captures after a windowed loop and ships no "
              "headless benchmark mode or prebuilt binary in the source repository, so the numbers above "
              "are the C+ port's own measured cost.\n")
    text = "\n".join(md) + "\n"
    for d in rows:
        print(json.dumps(d))
    if "--write" in sys.argv:
        with open(os.path.join(os.path.dirname(__file__), "results.md"), "w") as f:
            f.write(text)
        print("wrote results.md")


if __name__ == "__main__":
    main()
