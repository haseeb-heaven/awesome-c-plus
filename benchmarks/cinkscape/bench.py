#!/usr/bin/env python3
"""Benchmark cinkscape: SVG parse, software rasterise (+ PNG encode) and edit ops.

Baseline: librsvg's `rsvg-convert` (the reference SVG rasteriser installed on
this machine), measured with the same output size and background.
Timings are the minimum of 5 runs of 12 iterations to reduce noise from other
work on the machine.

Usage:
    python3 benchmarks/cinkscape/bench.py [--iters N] [--json out.json]

Zero network access. Requires apps/cinkscape/bin/cinkscape (build with
apps/cinkscape/build.sh).
"""

import argparse
import json
import math
import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cinkscape" / "bin" / "cinkscape"
SAMPLES = ROOT / "apps" / "cinkscape" / "samples"
RSVG = shutil.which("rsvg-convert")


def make_stress_svg(path: Path, shapes: int = 180):
    """Generate a dense vector document inside cinkscape's 192-shape limit:
    a rounded background, rings, rounded rects, bezier ribbons and text."""
    parts = ['<svg xmlns="http://www.w3.org/2000/svg" width="800" height="600" viewBox="0 0 800 600">']
    parts.append('<rect x="0" y="0" width="800" height="600" fill="#f8fafc"/>')
    palette = ["#4460e6", "#e5484d", "#12a594", "#ffb020", "#8e4ec6", "#0ea5e9", "#f472b6", "#22c55e"]
    n = 1
    i = 0
    while n < shapes and i < 400:
        col = palette[i % len(palette)]
        kind = i % 3
        x = 30 + (i * 53) % 700
        y = 30 + (i * 37) % 500
        if kind == 0:
            parts.append(f'<circle cx="{x}" cy="{y}" r="{8 + (i % 5) * 4}" fill="{col}" opacity="0.85"/>')
        elif kind == 1:
            parts.append(
                f'<rect x="{x}" y="{y}" width="{18 + (i % 4) * 8}" height="{12 + (i % 3) * 6}" rx="4" '
                f'fill="{col}" stroke="#1d2433" stroke-width="1.5" transform="rotate({(i * 7) % 40} {x} {y})"/>'
            )
        else:
            parts.append(
                f'<path d="M {x} {y} C {x + 40} {y - 50} {x + 90} {y + 50} {x + 130} {y} '
                f'Q {x + 150} {y - 30} {x + 170} {y + 10}" fill="none" stroke="{col}" stroke-width="4"/>'
            )
        n += 1
    parts.append('<text x="30" y="585" font-size="20" fill="#1d2433">cinkscape stress document</text>')
    path.write_text("\n".join(parts) + "\n</svg>\n")


def time_cmd(cmd, repeat=3):
    best = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        res = subprocess.run(cmd, capture_output=True)
        dt = (time.perf_counter() - t0) * 1000.0
        if res.returncode != 0:
            return None, res.stderr.decode(errors="replace")
        best = dt if best is None else min(best, dt)
    return best, ""


def bench_binary(svg: Path, width: int, height: int, iters: int):
    out = subprocess.run(
        [str(BIN), "bench", str(svg), "--iters", str(iters), "--width", str(width), "--height", str(height)],
        capture_output=True, text=True,
    )
    if out.returncode != 0:
        raise RuntimeError(out.stderr)
    return json.loads(out.stdout)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iters", type=int, default=8)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    if not BIN.exists():
        sys.exit(f"missing {BIN}; run apps/cinkscape/build.sh first")

    tmp = Path(tempfile.mkdtemp(prefix="cinkscape-bench-"))
    stress = tmp / "stress.svg"
    make_stress_svg(stress, 180)
    files = [
        ("logo.svg", SAMPLES / "logo.svg", 480, 320),
        ("shapes.svg", SAMPLES / "shapes.svg", 640, 400),
        ("bezier.svg", SAMPLES / "bezier.svg", 640, 400),
        ("stress.svg (180 shapes)", stress, 800, 600),
    ]
    results = {
        "machine": f"{platform.system()} {platform.machine()}",
        "cpu": subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True, text=True).stdout.strip()
        if platform.system() == "Darwin" else platform.processor(),
        "iters": args.iters,
        "binary_bytes": BIN.stat().st_size,
        "render": [],
        "edit_op": {},
        "reference": RSVG or None,
    }

    print(f"cinkscape benchmark — {results['machine']} ({results['cpu']})\n")
    hdr = f"{'file':28s} {'size':>9s} {'shapes':>6s} {'parse ms':>9s} {'render ms':>10s} {'png ms':>8s} {'total ms':>9s} {'ours MP/s':>9s}"
    if RSVG:
        hdr += f" {'rsvg ms':>9s} {'rsvg MP/s':>9s} {'vs rsvg':>8s}"
    print(hdr)
    for label, path, w, h in files:
        runs = [bench_binary(path, w, h, args.iters) for _ in range(5)]
        r = {
            "shapes": runs[0]["shapes"],
            "parse_ms": min(x["parse_ms"] for x in runs),
            "render_ms": min(x["render_ms"] for x in runs),
            "png_ms": min(x["png_ms"] for x in runs),
        }
        mpx = (w * h) / 1e6
        total = r["render_ms"] + r["png_ms"]
        row = {
            "label": label,
            "file": path.name,
            "width": w,
            "height": h,
            "shapes": r["shapes"],
            "parse_ms": r["parse_ms"],
            "render_ms": r["render_ms"],
            "png_ms": r["png_ms"],
            "total_ms": total,
            "mpx_per_s": mpx / (total / 1000.0),
        }
        line = f"{label:28s} {w}x{h:<4d} {r['shapes']:6d} {r['parse_ms']:9.3f} {r['render_ms']:10.3f} {r['png_ms']:8.3f} {total:9.3f} {row['mpx_per_s']:9.2f}"
        if RSVG:
            ref_png = tmp / (path.stem + "_rsvg.png")
            rsvg_ms, err = time_cmd([RSVG, "-w", str(w), "-h", str(h), "-o", str(ref_png), str(path)], repeat=5)
            if rsvg_ms is None:
                line += f" {'err':>9s}"
            else:
                row["rsvg_ms"] = rsvg_ms
                row["rsvg_mpx_per_s"] = mpx / (rsvg_ms / 1000.0)
                row["vs_rsvg"] = total / rsvg_ms
                line += f" {rsvg_ms:9.2f} {row['rsvg_mpx_per_s']:9.2f} {row['vs_rsvg']:7.2f}x"
        print(line)
        results["render"].append(row)

    # edit-op throughput: 100 move ops in one `edit` invocation (--op-file)
    base = tmp / "edit_base.svg"
    base.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="800" height="600" viewBox="0 0 800 600"></svg>')
    ops = ["add-rect 0 0 100 80 fill=#4460e6"] + [f"move-raw {1 if i % 2 == 0 else -1} 0" for i in range(100)]
    opfile = tmp / "ops.txt"
    opfile.write_text("\n".join(ops) + "\n")
    edit_ms, err = time_cmd(
        [str(BIN), "edit", str(base), "-o", str(tmp / "edit_out.svg"), "--op-file", str(opfile)], repeat=5
    )
    if edit_ms is None:
        raise RuntimeError(err)
    results["edit_op"] = {"ops": len(ops), "total_ms": edit_ms, "ms_per_op": edit_ms / len(ops)}
    print(f"\nedit throughput: {len(ops)} ops in {edit_ms:.2f} ms = {edit_ms / len(ops):.3f} ms/op (includes SVG load + save)")

    # parse-only throughput on the stress document (repeated parse in-process)
    p = bench_binary(stress, 800, 600, 40)
    results["parse_ms_stress"] = p["parse_ms"]
    print(f"parse-only: stress.svg (180 shapes) = {p['parse_ms']:.3f} ms/parse")

    if args.json:
        Path(args.json).write_text(json.dumps(results, indent=2))
    shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
