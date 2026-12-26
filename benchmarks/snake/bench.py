#!/usr/bin/env python3
"""Benchmark snake: deterministic scripted play rendered by the software
700x560 framebuffer with no window (`snake --bench N`)."""
import json
import os
import platform
import subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games", "snake", "bin", "snake")


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games", "snake", "build.sh")], check=True)
    rows = []
    for n in (300, 900, 1800, 3600):
        out = subprocess.run([BIN, "--bench", str(n)], capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print("frames=%5d  %.3f ms/frame  %.1f fps  hash=%s" % (n, d["ms_per_frame"], d["fps"], d["hash"]))
    md = []
    md.append("# snake benchmark results\n")
    md.append("Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary "
              "(`c+ build --release --sanitize=none`). The binary runs a fixed 1/60 s step loop of a "
              "deterministic input script through the full grid snake on a 24x16 board with the full software renderer (700x560 framebuffer: checkerboard, grid, snake sprites, food, HUD), with no window.\n")
    md.append("Run `python3 benchmarks/snake/bench.py` to reproduce.\n")
    md.append("| Frames | ms / frame | Frames per second | Frame hash | State |")
    md.append("| ---: | ---: | ---: | ---: | --- |")
    for d in rows:
        state = ", ".join("%s=%s" % (k, d[k]) for k in d if k not in ("frames", "ms_per_frame", "fps", "hash"))
        md.append("| %d | %.3f | %.1f | `%s` | %s |" % (d["frames"], d["ms_per_frame"], d["fps"], d["hash"], state))
    md.append("")
    md.append("The timing covers simulation + software rendering per frame. The input script is fixed, so the "
              "frame hash is identical across runs (asserted by `tests/snake/`). No external baseline is "
              "quoted: the games are interactive software-rendered demos with no headless mode to compare against; "
              "the numbers above are the C+ port's own measured cost.\n")
    text = "\n".join(md) + "\n"
    for d in rows:
        print(json.dumps(d))
    if "--write" in __import__("sys").argv:
        with open(os.path.join(os.path.dirname(__file__), "results.md"), "w") as f:
            f.write(text)
        print("wrote results.md")


if __name__ == "__main__":
    main()
