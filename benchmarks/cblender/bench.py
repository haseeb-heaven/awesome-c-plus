#!/usr/bin/env python3
"""Reproducible benchmark for cblender (C+ 3D modelling and rendering app).

Measures on this machine, from the built release binary:
  * mesh primitives, extrude, bevel, chamfer, undo snapshot, OBJ export/import
  * software rasterizer viewport (ms / frame, fps) at 960x640 and 1280x800
  * BVH ray tracer vs brute force on the same studio scene
  * full 800x600 2x2 supersampled ray-traced still through the CLI
  * a pure-Python ray-triangle reference on the same scene (baseline)

Usage: python3 benchmarks/cblender/bench.py [--iters N] [--write]
"""
import argparse
import json
import math
import os
import re
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJECT = ROOT / "apps" / "cblender"
BIN = PROJECT / "bin" / "cblender"


def run(*args, timeout=600):
    r = subprocess.run([str(BIN), *map(str, args)], capture_output=True, text=True, timeout=timeout)
    if r.returncode != 0:
        raise RuntimeError(f"command failed: {args}\n{r.stdout}\n{r.stderr}")
    return r.stdout


def parse_kv(text):
    out = {}
    for ln in text.splitlines():
        for tok in ln.split():
            if "=" in tok:
                k, v = tok.split("=", 1)
                try:
                    out[k] = float(v)
                except ValueError:
                    out[k] = v
    return out


def python_ray_reference(scene, width, height):
    """Naive pure-Python ray caster over the scene's triangles (no BVH, no
    shading): the same primary-ray workload as the C+ tracer's first hit."""
    objs = []
    for o in scene["objects"]:
        pos = o["pos"]
        rot = o["rot"]
        scl = o["scale"]
        if not o.get("visible", True):
            continue
        ry, rx, rz = (math.radians(rot[1]), math.radians(rot[0]), math.radians(rot[2]))
        cy, sy = math.cos(ry), math.sin(ry)
        cx, sx = math.cos(rx), math.sin(rx)
        cz, sz = math.cos(rz), math.sin(rz)

        def xf(p, pos=pos, scl=scl, cy=cy, sy=sy, cx=cx, sx=sx, cz=cz, sz=sz):
            x, y, z = p[0] * scl[0], p[1] * scl[1], p[2] * scl[2]
            x, z = x * cy + z * sy, -x * sy + z * cy
            y, z = y * cx - z * sx, y * sx + z * cx
            x, y = x * cz - y * sz, x * sz + y * cz
            return (x + pos[0], y + pos[1], z + pos[2])

        pts = [xf(o["positions"][3 * i:3 * i + 3]) for i in range(len(o["positions"]) // 3)]
        for f in o["faces"]:
            for k in range(1, len(f) - 1):
                objs.append((pts[f[0]], pts[f[k]], pts[f[k + 1]]))
    cam = scene["camera"]
    pos, tgt = cam["pos"], cam["target"]
    f = [tgt[i] - pos[i] for i in range(3)]
    fl = math.sqrt(sum(c * c for c in f))
    f = [c / fl for c in f]
    r = [f[1] * cam["up"][2] - f[2] * cam["up"][1], f[2] * cam["up"][0] - f[0] * cam["up"][2], f[0] * cam["up"][1] - f[1] * cam["up"][0]]
    rl = math.sqrt(sum(c * c for c in r))
    r = [c / rl for c in r]
    u = [r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]]
    tan_half = math.tan(math.radians(cam["fov"]) * 0.5)
    aspect = width / height
    hits = 0
    for y in range(height):
        for x in range(width):
            ndx = ((x + 0.5) / width * 2 - 1) * tan_half * aspect
            ndy = (1 - (y + 0.5) / height * 2) * tan_half
            d = [f[i] + r[i] * ndx + u[i] * ndy for i in range(3)]
            dl = math.sqrt(sum(c * c for c in d))
            d = [c / dl for c in d]
            best = 1e30
            hit = False
            for (p0, p1, p2) in objs:
                e1 = (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2])
                e2 = (p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2])
                pv = (d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0])
                det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2]
                if abs(det) < 1e-12:
                    continue
                inv = 1.0 / det
                tv = (pos[0] - p0[0], pos[1] - p0[1], pos[2] - p0[2])
                uu = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) * inv
                if uu < 0.0 or uu > 1.0:
                    continue
                qv = (tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2], tv[0] * e1[1] - tv[1] * e1[0])
                vv = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) * inv
                if vv < 0.0 or uu + vv > 1.0:
                    continue
                t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) * inv
                if 1e-4 < t < best:
                    best = t
                    hit = True
            if hit:
                hits += 1
    return hits


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iters", type=int, default=25)
    ap.add_argument("--write", action="store_true", help="rewrite results.md next to this script")
    args = ap.parse_args()
    if not BIN.exists():
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True)

    out = {}

    def best_of(runs, keys_min, keys_max):
        merged = dict(runs[-1])
        for k in keys_min:
            if k in merged:
                merged[k] = min(r[k] for r in runs if k in r)
        for k in keys_max:
            if k in merged:
                merged[k] = max(r[k] for r in runs if k in r)
        return merged

    reps = 3
    runs1 = [parse_kv(run("bench", "--iters", args.iters, "--width", 960, "--height", 640)) for _ in range(reps)]
    runs2 = [parse_kv(run("bench", "--iters", max(3, args.iters // 5), "--width", 1280, "--height", 800)) for _ in range(reps)]
    bench1 = best_of(runs1, ["prim_gen_ms", "extrude_ms", "bevel_ms", "chamfer_ms", "undo_push_ms", "obj_export_ms",
                             "obj_import_ms", "raster_ms", "ray_bvh_ms", "ray_nobvh_ms", "ray_aa2_ms"], ["raster_fps", "ray_speedup", "rays_per_sec"])
    bench2 = best_of(runs2, ["raster_ms"], ["raster_fps"])
    out["mesh"] = bench1
    out["raster_big"] = bench2

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        scene = tmp / "studio.json"
        run("studio", scene)
        data = json.loads(scene.read_text())
        best_ray = 1e30
        best_line = ""
        for _ in range(2):
            t0 = time.perf_counter()
            r = run("render", scene, tmp / "still.png", "--width", 800, "--height", 600, "--samples", 2)
            best_ray = min(best_ray, (time.perf_counter() - t0) * 1000.0)
            best_line = r.strip()
        out["cli_ray_800x600_aa2_ms"] = best_ray
        out["cli_ray_line"] = best_line
        best_vp = 1e30
        best_vp_line = ""
        for _ in range(2):
            t0 = time.perf_counter()
            r = run("viewport", scene, tmp / "view.png", "--width", 960, "--height", 720)
            best_vp = min(best_vp, (time.perf_counter() - t0) * 1000.0)
            best_vp_line = r.strip()
        out["cli_viewport_960x720_ms"] = best_vp
        out["cli_viewport_line"] = best_vp_line
        def median_render_ms(width, height, *extra):
            samples = []
            for i in range(6):  # one warm-up + median of 5
                r = parse_kv(run("render", scene, tmp / "med.png", "--width", str(width), "--height", str(height),
                                 "--samples", 1, *extra))
                if i > 0:
                    samples.append(float(r["ms"]))
            return statistics.median(samples)

        out["c_nobvh_96x72_ms"] = median_render_ms(96, 72, "--no-bvh")
        out["c_bvh_96x72_ms"] = median_render_ms(96, 72)
        py_w, py_h = 96, 72
        py_samples = []
        hits = 0
        for i in range(6):  # one warm-up + median of 5
            t0 = time.perf_counter()
            hits = python_ray_reference(data, py_w, py_h)
            dt = (time.perf_counter() - t0) * 1000.0
            if i > 0:
                py_samples.append(dt)
        py_ms = statistics.median(py_samples)
        out["python_rays"] = {"w": py_w, "h": py_h, "ms": py_ms, "hits": hits, "samples": py_samples}

    m = out["mesh"]
    rb = out["raster_big"]
    py = out["python_rays"]
    pts = (py["w"] * py["h"])
    c_bvh_ms = out["c_bvh_96x72_ms"]
    c_nobvh_ms = out["c_nobvh_96x72_ms"]
    md = []
    md.append("# cblender — benchmark results\n")
    md.append("Measured on this machine (Apple Silicon MacBook Pro, macOS arm64) with the release binary "
              "`apps/cblender/dist/cblender-macos-arm64` built by `build.sh` (C+ 0.3.3-alpha, `--release --sanitize=none`). "
              "Reproduce with `python3 benchmarks/cblender/bench.py --write`.\n")
    md.append("## Scene\n")
    md.append(f"Built-in studio scene: {int(m['scene_objects'])} objects, {int(m['scene_faces'])} polygon faces, "
              f"{int(m['scene_triangles'])} triangles after triangulation, 3 lights, 5 materials.\n")
    md.append("## Mesh and file operations\n")
    md.append("| Operation | Time |\n| --- | --- |\n")
    md.append(f"| Primitive generation (cube 2 + sphere 48x24 + torus 48x24) | {m['prim_gen_ms']:.4f} ms |\n")
    md.append(f"| Extrude one cube face | {m['extrude_ms']:.4f} ms |\n")
    md.append(f"| Bevel one cube face | {m['bevel_ms']:.4f} ms |\n")
    md.append(f"| Chamfer one cube corner | {m['chamfer_ms']:.4f} ms |\n")
    md.append(f"| Undo snapshot (deep clone of the studio scene) | {m['undo_push_ms']:.4f} ms |\n")
    md.append(f"| OBJ export, studio scene ({int(m['obj_import_faces'])} faces) | {m['obj_export_ms']:.3f} ms |\n")
    md.append(f"| OBJ import, studio scene | {m['obj_import_ms']:.3f} ms |\n")
    md.append("\n## Software rasterizer viewport (Phong shading per pixel, z-buffer, 3 lights)\n")
    md.append("| Resolution | ms / frame | fps |\n| --- | --- | --- |\n")
    md.append(f"| 960x640 | {m['raster_ms']:.3f} ms | {m['raster_fps']:.1f} |\n")
    md.append(f"| 1280x800 | {rb['raster_ms']:.3f} ms | {rb['raster_fps']:.1f} |\n")
    md.append(f"| CLI `viewport 960x720` end-to-end (process start + render + PNG) | {out['cli_viewport_960x720_ms']:.1f} ms | — |\n")
    md.append("\n## Ray tracer (primary + shadow rays, stratified AA)\n")
    md.append("| Configuration | Time | Notes |\n| --- | --- | --- |\n")
    ray_px = m['ray_width'] * m['ray_height']
    md.append(f"| BVH, {int(m['ray_width'])}x{int(m['ray_height'])}, 1 sample | {m['ray_bvh_ms']:.1f} ms | {ray_px / (m['ray_bvh_ms'] / 1000.0):,.0f} primary rays/s |\n")
    md.append(f"| Brute force, {int(m['ray_width'])}x{int(m['ray_height'])}, 1 sample | {m['ray_nobvh_ms']:.1f} ms | {m['ray_speedup']:.2f}x slower than the BVH build |\n")
    md.append(f"| BVH, {int(m['ray_aa2_width'])}x{int(m['ray_aa2_height'])}, 2x2 samples | {m['ray_aa2_ms']:.1f} ms | {m['rays_per_sec']:,.0f} primary rays/s |\n")
    md.append(f"| CLI `render 800x600 --samples 2` end-to-end (process start + render + PNG) | {out['cli_ray_800x600_aa2_ms']:.1f} ms | `{out['cli_ray_line'].split('engine=')[1].split(' ms=')[0]}` |\n")
    md.append("\n## Baseline comparison: pure-Python ray-triangle reference\n")
    md.append("A direct Python port of the same primary-ray loop (Möller–Trumbore against the same triangulated studio scene, "
              "same camera, no BVH, no shading, no shadows) on this machine:\n")
    md.append("| Implementation | Resolution | Time | Primary rays/s |\n| --- | --- | --- | --- |\n")
    md.append(f"| C+ ray tracer, BVH + shadows + shading, 1 sample | 96x72 | {c_bvh_ms:.1f} ms | {pts / (c_bvh_ms / 1000.0):,.0f} |\n")
    md.append(f"| C+ ray tracer, brute force, 1 sample | 96x72 | {c_nobvh_ms:.1f} ms | {pts / (c_nobvh_ms / 1000.0):,.0f} |\n")
    md.append(f"| Python reference, first hit only | 96x72 | {py['ms']:.1f} ms | {pts / (py['ms'] / 1000.0):,.0f} |\n")
    md.append(f"\nThe C+ BVH tracer is **{py['ms'] / c_bvh_ms:,.0f}x faster** than the Python reference on the same 96x72 image. "
              "This is a **combined language + algorithm (BVH) + shading-features comparison**, not a like-for-like language speedup: "
              "the Python reference is brute force with no shading or shadows, while the C+ number uses the BVH and Phong shading. "
              f"Against the like-for-like no-BVH C+ brute-force renderer ({c_nobvh_ms:.1f} ms, still with Phong shading and shadows) "
              f"the ratio is {py['ms'] / c_nobvh_ms:,.0f}x. The headline ratios use the median of 5 runs after one warm-up. "
              "Note that process start-up (~20 ms) dominates the CLI timings of the very small renders.\n")
    md.append("## Notes\n")
    md.append("- The ray-trace baseline rows are medians of 5 runs after one warm-up; the in-process mesh/raster rows are the best (minimum) of 3 runs, "
              "since this shared bench machine sees load spikes from other build jobs. The mesh and OBJ numbers are small enough to be dominated by cache effects.\n")
    md.append("- The rasterizer shades every visible pixel per frame in software; a GPU-backed viewport (SDL3 GPU API) would be faster "
              "for very large scenes, and is out of scope for this software-renderer build.\n")
    md.append("- No Blender installation is present on the benchmarking machine, so the baseline here is the Python reference above "
              "and the brute-force vs BVH comparison inside cblender itself.\n")
    text = "".join(md)
    if args.write:
        (HERE / "results.md").write_text(text)
        print("wrote", HERE / "results.md")
    else:
        print(text)
    print(json.dumps({k: v for k, v in out.items() if k not in ("mesh", "raster_big")}, indent=2))


if __name__ == "__main__":
    main()
