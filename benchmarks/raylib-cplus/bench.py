#!/usr/bin/env python3
"""Benchmark raylib-cplus: 8080 emulator step rate, sequencer synthesis, mandelbrot render."""
import json, os, platform, subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BIN = os.path.join(ROOT, "games-3d", "raylib-cplus", "bin", "raylib-cplus")


def run(args):
    out = subprocess.run([BIN] + args, capture_output=True, text=True, check=True).stdout
    return json.loads(out.strip().splitlines()[-1])


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "games-3d", "raylib-cplus", "build.sh")], check=True)
    res = {"machine": platform.machine(), "system": platform.system()}

    e = run(["--demo", "8080", "--headless", "--frames", "200"])
    steps = e["frames"] * e["steps_per_frame"]
    res["emulator"] = {"frames": e["frames"], "steps": steps, "ms": e["ms"],
                       "steps_per_sec": round(steps / (e["ms"] / 1000.0))}
    print(f"8080 emulator: {res['emulator']['steps_per_sec']:,} instructions/s ({e['ms']:.2f} ms for {e['frames']} VRAM frames)")

    s = run(["--demo", "seq", "--headless", "--bars", "16"])
    res["sequencer"] = {"bars": s["bars"], "samples": s["samples"], "ms": s["ms"],
                        "x_realtime": round((s["samples"] / 44100.0) / (s["ms"] / 1000.0), 1),
                        "peak": s["out_peak"], "rms": round(s["out_rms"], 1)}
    print(f"sequencer: {s['bars']} bars ({s['samples']} samples) in {s['ms']:.2f} ms = {res['sequencer']['x_realtime']}x realtime")

    m = run(["--demo", "mandel", "--headless", "--iter", "128"])
    px = m["width"] * m["height"]
    res["mandelbrot"] = {"pixels": px, "max_iter": m["max_iter"], "ms": m["ms"],
                         "px_per_sec": round(px / (m["ms"] / 1000.0))}
    print(f"mandelbrot: {px} px @ {m['max_iter']} iter in {m['ms']:.2f} ms = {res['mandelbrot']['px_per_sec']:,} px/s")
    print(json.dumps(res, indent=2))


if __name__ == "__main__":
    main()
