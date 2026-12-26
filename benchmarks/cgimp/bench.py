#!/usr/bin/env python3
"""Benchmarks for cgimp (C+ raster image editor).

Measures headless CLI filters and geometry on the 960x600 sample image and on
a 1920x1080 upscale, the PNG decode/encode round trip, the GUI first-frame
time on SDL's dummy driver, the --selftest runtime and the release binary size.
Where ImageMagick (`magick`) is installed, the equivalent operation is timed as
a baseline.  Results are printed as a Markdown table and as JSON.

Usage:  python3 benchmarks/cgimp/bench.py [--runs N] [--json]
"""
import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cgimp"
BIN = PROJECT / "bin" / "cgimp"
SAMPLE = PROJECT / "samples" / "landscape.png"


def run(cmd, env=None, timeout=180):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, env=env)


def median_ms(cmd, runs, env=None):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        res = run(cmd, env=env)
        times.append((time.perf_counter() - t0) * 1000.0)
        if res.returncode != 0:
            raise RuntimeError(f"command failed: {' '.join(map(str, cmd))}\n{res.stderr}")
    return statistics.median(times)


def peak_rss_kb(cmd, env=None):
    if sys.platform != "darwin":
        return None
    res = run(["/usr/bin/time", "-l", *cmd], env=env)
    for line in res.stderr.splitlines():
        if "maximum resident set size" in line:
            parts = line.split()
            for tok in parts:
                if tok.isdigit():
                    return int(tok) // 1024
    return None


def has_magick():
    return shutil.which("magick") is not None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    runs = max(1, args.runs)

    if not BIN.exists():
        res = run(["bash", str(PROJECT / "build.sh")])
        if res.returncode != 0:
            raise SystemExit(res.stderr)
    if not SAMPLE.exists():
        res = run(["python3", str(PROJECT / "samples" / "generate_sample.py")])
        if res.returncode != 0:
            raise SystemExit(res.stderr)

    tmp = Path(tempfile.mkdtemp(prefix="cgimp_bench_"))
    try:
        big = tmp / "big.png"
        res = run([str(BIN), "resize", str(SAMPLE), str(big), "--width", "1920", "--filter", "bilinear"])
        if res.returncode != 0:
            raise SystemExit(res.stderr)

        rows = []

        def bench(label, cmd, compare=None, compare_label=None):
            ms = median_ms(cmd, runs)
            rss = peak_rss_kb(cmd)
            base = median_ms(compare, runs) if compare else None
            rows.append({"label": label, "ms": round(ms, 2), "rss_kb": rss,
                         "baseline_ms": round(base, 2) if base is not None else None,
                         "baseline_label": compare_label, "cmd": " ".join(wrap(cmd))})
            return ms, base

        def wrap(cmd):
            return [str(c) if not str(c).startswith("/") else "~" + str(c).replace(str(ROOT), "") for c in cmd]

        env_gui = dict(os.environ)
        env_gui["SDL_VIDEO_DRIVER"] = "dummy"
        env_gui["SDL_AUDIODRIVER"] = "dummy"
        magick = has_magick()

        bench("--selftest (77 checks)",
              [str(BIN), "--selftest"])
        bench("info --json 960x600",
              [str(BIN), "info", str(SAMPLE), "--json"])
        bench("PNG decode+encode 960x600 (convert)",
              [str(BIN), "convert", str(SAMPLE), str(tmp / "a.png")],
              [shutil.which("magick"), str(SAMPLE), str(tmp / "m.png")] if magick else None,
              "magick in.png out.png")
        bench("gaussian blur sigma=2 960x600",
              [str(BIN), "filter", "blur", str(SAMPLE), str(tmp / "b.png"), "--sigma", "2"],
              [shutil.which("magick"), str(SAMPLE), "-gaussian-blur", "0x2", str(tmp / "mb.png")] if magick else None,
              "magick -gaussian-blur 0x2")
        bench("threshold 128 960x600",
              [str(BIN), "filter", "threshold", str(SAMPLE), str(tmp / "c.png"), "--level", "128"],
              [shutil.which("magick"), str(SAMPLE), "-threshold", "50%", str(tmp / "mc.png")] if magick else None,
              "magick -threshold 50%")
        bench("grayscale 960x600",
              [str(BIN), "filter", "grayscale", str(SAMPLE), str(tmp / "g.png")],
              [shutil.which("magick"), str(SAMPLE), "-colorspace", "gray", str(tmp / "mg.png")] if magick else None,
              "magick -colorspace gray")
        bench("resize 200% bilinear 960x600 -> 1920x1200",
              [str(BIN), "resize", str(SAMPLE), str(tmp / "r.png"), "--scale", "2", "--filter", "bilinear"],
              [shutil.which("magick"), str(SAMPLE), "-filter", "Triangle", "-resize", "200%", str(tmp / "mr.png")] if magick else None,
              "magick -resize 200%")
        bench("rotate 90 square 960x600",
              [str(BIN), "rotate", str(SAMPLE), str(tmp / "ro.png"), "--angle", "90"],
              [shutil.which("magick"), str(SAMPLE), "-rotate", "90", str(tmp / "mro.png")] if magick else None,
              "magick -rotate 90")
        bench("rotate 45 with resampling 960x600",
              [str(BIN), "rotate", str(SAMPLE), str(tmp / "r45.png"), "--angle", "45", "--bg", "000000"],
              [shutil.which("magick"), str(SAMPLE), "-background", "black", "-rotate", "45", str(tmp / "mr45.png")] if magick else None,
              "magick -rotate 45")
        bench("gaussian blur sigma=3 1920x1080",
              [str(BIN), "filter", "blur", str(big), str(tmp / "bb.png"), "--sigma", "3"],
              [shutil.which("magick"), str(big), "-gaussian-blur", "0x3", str(tmp / "mbb.png")] if magick else None,
              "magick -gaussian-blur 0x3")
        bench("JPEG encode quality 90 960x600",
              [str(BIN), "convert", str(SAMPLE), str(tmp / "s.jpg"), "--quality", "90"],
              [shutil.which("magick"), str(SAMPLE), "-quality", "90", str(tmp / "ms.jpg")] if magick else None,
              "magick -quality 90")
        first_frame = median_ms([str(BIN), "gui", str(SAMPLE), "--shot", str(tmp / "shot.png")], runs, env=env_gui)
        rows.append({"label": "GUI cold start to first frame (dummy SDL driver)", "ms": round(first_frame, 2),
                     "rss_kb": None, "baseline_ms": None, "baseline_label": None,
                     "cmd": "cgimp gui sample.png --shot shot.png"})

        out = {
            "binary_bytes": BIN.stat().st_size,
            "release_binary_bytes": (PROJECT / "dist" / "cgimp-macos-arm64").stat().st_size
            if (PROJECT / "dist" / "cgimp-macos-arm64").exists() else None,
            "sample": {"width": 960, "height": 600, "bytes": SAMPLE.stat().st_size},
            "big": {"width": 1920, "height": 1080, "bytes": big.stat().st_size},
            "runs": runs,
            "rows": rows,
        }
        if args.json:
            print(json.dumps(out, indent=2))
            return

        print(f"cgimp benchmark  (median of {runs} runs, macOS {os.uname().machine})")
        print(f"binary: {out['binary_bytes']} bytes, release: {out['release_binary_bytes']} bytes\n")
        hdr = "| Operation | cgimp | Peak RSS | Baseline |"
        print(hdr)
        print("| --- | ---: | ---: | --- |")
        for r in rows:
            rss = f"{r['rss_kb'] / 1024:.1f} MB" if r["rss_kb"] else "n/a"
            base = f"{r['baseline_label']}: {r['baseline_ms']:.1f} ms" if r["baseline_ms"] is not None else "n/a"
            print(f"| {r['label']} | {r['ms']:.1f} ms | {rss} | {base} |")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
