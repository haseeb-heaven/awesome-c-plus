#!/usr/bin/env python3
"""Benchmark formula-cplus: 20-car physics + software 3D renderer at 960x540.

Measures, on this machine, for every circuit:
  - ms/frame and fps for game_update + game_render (3D at 768x432, upscaled, HUD 960x540)
  - render ms and physics ms (from the binary's own timers)
  - release binary size and peak RSS of a headless frame render
"""
import json
import os
import platform
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "formula-cplus")
BIN = os.path.join(PROJ, "bin", "formula-cplus")
CIRCUITS = ["BASTION", "LIONHEART", "OBSIDIAN BAY", "OLDWOOD", "DOMINION"]


def peak_rss_mb():
    """Peak resident set size of a --frames run, in MB."""
    try:
        r = subprocess.run(["/usr/bin/time", "-l", BIN, "--frames", "30", "--warmup", "120"],
                           capture_output=True, text=True, timeout=120)
        m = re.search(r"(\d+)\s+maximum resident set size", r.stderr)
        if m:
            return int(m.group(1)) / (1024.0 * 1024.0)
    except Exception:
        pass
    import resource
    return resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss / (1024.0 * 1024.0)


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True)
    frames = int(sys.argv[1]) if len(sys.argv) > 1 else 300
    rows = []
    for cid, name in enumerate(CIRCUITS):
        out = subprocess.run([BIN, "--bench", str(frames), "--circuit", str(cid)],
                             capture_output=True, text=True, check=True).stdout
        d = json.loads(out.strip().splitlines()[-1])
        rows.append(d)
        print(f"{name:13s} {d['ms_per_frame']:6.2f} ms/frame  {d['fps']:6.1f} fps  "
              f"(render {d['render_ms']:5.2f} ms, physics {d['physics_ms']:.3f} ms)  hash={d['hash']}")
    fps = [r["fps"] for r in rows]
    ms = [r["ms_per_frame"] for r in rows]
    size = os.path.getsize(BIN)
    rss = peak_rss_mb()
    summary = {
        "machine": platform.machine(),
        "system": platform.system(),
        "frames": frames,
        "cars": 20,
        "resolution": "960x540 (3D view rendered at 768x432 and upscaled; HUD at 960x540)",
        "fps_min": round(min(fps), 1),
        "fps_max": round(max(fps), 1),
        "fps_mean": round(sum(fps) / len(fps), 1),
        "ms_per_frame_mean": round(sum(ms) / len(ms), 2),
        "binary_bytes": size,
        "peak_rss_mb": round(rss, 1),
        "circuits": rows,
    }
    print(json.dumps(summary, indent=2))
    out_path = os.path.join(os.path.dirname(__file__), "results.json")
    with open(out_path, "w") as fh:
        json.dump(summary, fh, indent=2)


if __name__ == "__main__":
    main()
