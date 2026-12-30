#!/usr/bin/env python3
"""Benchmark voxel-runner: deterministic autopilot demo stepping + mesh batch
build + full OpenGL 3.3 frame draw (960x600) in a hidden SDL3 window."""
import json
import os
import platform
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games", "voxel-runner", "bin", "voxel-runner")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games", "voxel-runner", "build.sh")], check=True)
    rows = []
    for n in (300, 900, 1800, 3600):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print("frames=%5d  %.3f ms/frame  %.1f fps  hash=%s  score=%d  verts=%d"
              % (n, d["ms_per_frame"], d["fps"], d["hash"], d["score"], d["verts"]))
    md = []
    md.append("# voxel-runner benchmark results\n")
    md.append("Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary "
              "(`c+ build --release --sanitize=none`). Each frame steps the deterministic autopilot "
              "demo at a fixed 1/60 s, rebuilds the single batched box mesh (highway, scrolling lane "
              "stripes, skyline towers, obstacles, hover craft), uploads it once and draws it with the "
              "OpenGL 3.3 core pipeline (directional + hemisphere lighting, distance fog) plus the "
              "alpha-blended HUD overlay, in a hidden 960x600 SDL3 window with vsync off.\n")
    md.append("Run `python3 benchmarks/voxel-runner/bench.py` to reproduce.\n")
    md.append("| Frames | ms / frame | Frames per second | Frame hash | Score | Vertices | Indices |")
    md.append("| ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for d in rows:
        md.append("| %d | %.3f | %.1f | `%s` | %d | %d | %d |"
                  % (d["frames"], d["ms_per_frame"], d["fps"], d["hash"], d["score"], d["verts"], d["indices"]))
    md.append("")
    md.append("The timing covers simulation + mesh generation + GPU upload + one indexed draw + HUD "
              "upload/draw + `glFinish()` per frame; the one-off `glReadPixels` hash happens after the "
              "timed loop. The input script is fixed, so the frame hash is identical across runs "
              "(asserted by `tests/voxel-runner/`). No external baseline is quoted: the Goose original "
              "is an interactive vsync-locked GPU window with no headless benchmark mode, so only the "
              "C+ port's own measured cost is reported here.\n")
    text = "\n".join(md) + "\n"
    for d in rows:
        print(json.dumps(d))
    if "--write" in sys.argv:
        with open(os.path.join(os.path.dirname(__file__), "results.md"), "w") as f:
            f.write(text)
        print("wrote results.md")


if __name__ == "__main__":
    main()
