#!/usr/bin/env python3
"""Benchmark sky-dash: deterministic demo run (seed 909) rendered by the
960x540 software framebuffer with no window (`sky-dash --bench N`)."""
import json
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games", "sky-dash", "bin", "sky-dash")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games", "sky-dash", "build.sh")], check=True)
    rows = []
    for n in (300, 900, 1800, 3600):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print("frames=%5d  %.3f ms/frame  %.1f fps  hash=%s" % (n, d["ms_per_frame"], d["fps"], d["hash"]))
    md = []
    md.append("# sky-dash benchmark results\n")
    md.append("Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary "
              "(`c+ --release --sanitize=none`), headless mode `--bench N`: fixed 1/60 s steps of the "
              "deterministic demo run (seed 909, the original's `--demo` autopilot: jumps gaps and "
              "lasers, slides under drones) with the full 960x540 software renderer (6 sky bands, "
              "28 twinkling stars, the segmented sun, far/mid parallax skyline with lit windows, "
              "rooftops with neon trim, coins/shields/lasers/drones, scarf trail, hero, alpha particles "
              "and HUD), no window.\n")
    md.append("Run `python3 benchmarks/sky-dash/bench.py` to reproduce.\n")
    md.append("| Frames | ms / frame | Frames per second | Frame hash | Score | Distance (m) | Coins |")
    md.append("| ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for d in rows:
        md.append("| %d | %.3f | %.1f | `%s` | %d | %.1f | %d |" % (
            d["frames"], d["ms_per_frame"], d["fps"], d["hash"], d["score"], d["distance"], d["coins"]))
    md.append("")
    md.append("The timing covers simulation + software rendering per frame. The deterministic run "
              "produces the same frame hash for the same seed and frame count (asserted by "
              "`tests/sky-dash/`). No external baseline is quoted: the Goose original renders batched "
              "quads through sokol_gfx in a window with no headless benchmark entry point, so the numbers "
              "above are the C+ port's own measured cost.\n")
    text = "\n".join(md) + "\n"
    for d in rows:
        print(json.dumps(d))
    if "--write" in sys.argv:
        with open(os.path.join(os.path.dirname(__file__), "results.md"), "w") as f:
            f.write(text)
        print("wrote results.md")


if __name__ == "__main__":
    main()
