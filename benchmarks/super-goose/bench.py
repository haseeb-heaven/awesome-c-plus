#!/usr/bin/env python3
"""Benchmark super-goose: deterministic demo run (seed 2026) rendered by the
960x540 software framebuffer with no window (`super-goose --bench N`)."""
import json
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games", "super-goose", "bin", "super-goose")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games", "super-goose", "build.sh")], check=True)
    rows = []
    for n in (300, 900, 1800, 3600):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print("frames=%5d  %.3f ms/frame  %.1f fps  hash=%s" % (n, d["ms_per_frame"], d["fps"], d["hash"]))
    md = []
    md.append("# super-goose benchmark results\n")
    md.append("Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary "
              "(`c+ --release --sanitize=none`), headless mode `--bench N`: fixed 1/60 s steps of the "
              "deterministic demo run (seed 2026, the original's `--demo` controller: runs right, jumps "
              "pipes/pits/foes, bonks blocks) with the full 960x540 software renderer (per-world 3-band "
              "sky, parallax clouds/hills, 112x15 tilemap with textured tiles, lava, castle, feather, "
              "patrolling foes, the multi-quad Super Goose, popups, particles and HUD), no window.\n")
    md.append("Run `python3 benchmarks/super-goose/bench.py` to reproduce.\n")
    md.append("| Frames | ms / frame | Frames per second | Frame hash | Score | Coins | World |")
    md.append("| ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for d in rows:
        md.append("| %d | %.3f | %.1f | `%s` | %d | %d | %d |" % (
            d["frames"], d["ms_per_frame"], d["fps"], d["hash"], d["score"], d["coins"], d["world"]))
    md.append("")
    md.append("The timing covers simulation + software rendering per frame. The deterministic run "
              "produces the same frame hash for the same seed and frame count and the demo AI progresses "
              "through the worlds (see `tests/super-goose/`, which also drives the save/resume path "
              "headlessly). No external baseline is quoted: the Goose original renders through "
              "sokol_gfx in a window without a headless benchmark entry point, so the numbers above are "
              "the C+ port's own measured cost.\n")
    text = "\n".join(md) + "\n"
    for d in rows:
        print(json.dumps(d))
    if "--write" in sys.argv:
        with open(os.path.join(os.path.dirname(__file__), "results.md"), "w") as f:
            f.write(text)
        print("wrote results.md")


if __name__ == "__main__":
    main()
