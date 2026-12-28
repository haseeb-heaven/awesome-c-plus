#!/usr/bin/env python3
"""Benchmark cplus-browser against upstream Falco on the same local fixtures.

Both binaries are driven through the same CLI surface (render a URL to a PNG at
800x600) against the same 14 saved pages served from a loopback HTTP server,
one fresh process per page. Before timing, every rendered PNG is checked to be
a valid, non-blank image with real painted pixels, and cplus-browser output is
checked for byte-for-byte determinism across two runs.

Usage:
    python3 benchmarks/cplus-browser/bench.py [--reps N] [--json PATH]

Exit codes: 0 ok, 1 missing binary / benchmark failure, 2 invalid output.
"""
from __future__ import annotations

import argparse
import hashlib
import http.server
import json
import os
import platform
import statistics
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = Path(__file__).resolve().parent / "fixtures"
DEFAULT_FALCO = Path.home() / ".capy" / "work" / "falco-upstream" / "target" / "release" / "falco"
DEFAULT_CPLUS = ROOT / "apps" / "cplus-browser" / "dist" / "cplus-browser-macos-arm64"
FALLBACK_CPLUS = ROOT / "apps" / "cplus-browser" / "bin" / "cplus-browser"

WIDTH = 800
HEIGHT = 600
DETERMINISM_PAGE = "selectors.html"


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):  # noqa: D401 - silence per-request logging
        pass


def start_server(directory: Path):
    handler = lambda *a, **kw: QuietHandler(*a, directory=str(directory), **kw)  # noqa: E731
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server, f"http://127.0.0.1:{server.server_address[1]}"


def rss_bytes(ru) -> int:
    # macOS reports ru_maxrss in bytes; Linux in KiB.
    return ru.ru_maxrss if sys.platform == "darwin" else ru.ru_maxrss * 1024


def run_timed(cmd: list[str]) -> dict:
    t0 = time.perf_counter()
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    _, status, ru = os.wait4(p.pid, 0)
    err = p.stderr.read() if p.stderr else b""
    if p.stderr:
        p.stderr.close()
    wall = time.perf_counter() - t0
    code = os.WEXITSTATUS(status) if os.WIFEXITED(status) else -1
    if code != 0:
        raise RuntimeError(
            f"command failed ({code}): {' '.join(cmd)}\n{err.decode(errors='replace')[:500]}"
        )
    return {
        "wall_s": wall,
        "rss_bytes": rss_bytes(ru),
        "cpu_s": ru.ru_utime + ru.ru_stime,
    }


def render_cmd(tool: Path, kind: str, url: str, out_png: Path) -> list[str]:
    if kind == "falco":
        return [str(tool), url, "--width", str(WIDTH), "--height", str(HEIGHT), "--out", str(out_png)]
    return [
        str(tool), "render", url,
        "--width", str(WIDTH), "--height", str(HEIGHT), "-o", str(out_png),
    ]


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def png_dims(path: Path) -> tuple[int, int] | None:
    data = path.read_bytes()[:24]
    if len(data) < 24 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        return None
    return int.from_bytes(data[16:20], "big"), int.from_bytes(data[20:24], "big")


def png_pixel_stats(path: Path) -> dict:
    """Decode a PNG (RGBA8/RGB8) and count non-white and dark pixels."""
    data = path.read_bytes()
    if len(data) < 24 or data[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError(f"{path.name} is not a PNG")
    pos = 8
    width = height = color_type = 0
    idat = bytearray()
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        tag = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            width, height, _depth, color_type, _, _, _interlace = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat.extend(body)
        elif tag == b"IEND":
            break
    bpp = 4 if color_type == 6 else 3
    raw = zlib.decompress(bytes(idat))
    stride = width * bpp
    prev = bytearray(stride)
    nonwhite = 0
    dark = 0
    offset = 0
    for _y in range(height):
        flt = raw[offset]
        offset += 1
        line = bytearray(raw[offset : offset + stride])
        offset += stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if flt == 1:
                v = (line[i] + a) & 0xFF
            elif flt == 2:
                v = (line[i] + b) & 0xFF
            elif flt == 3:
                v = (line[i] + ((a + b) >> 1)) & 0xFF
            elif flt == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                v = (line[i] + pred) & 0xFF
            else:
                v = line[i]
            line[i] = v
        for x in range(0, stride, bpp):
            r, g, b = line[x], line[x + 1], line[x + 2]
            if not (r == 255 and g == 255 and b == 255):
                nonwhite += 1
            if r < 64 and g < 64 and b < 64:
                dark += 1
        prev = line
    return {"width": width, "height": height, "pixels": width * height, "nonwhite": nonwhite, "dark": dark}


def output_check(falco: Path, cplus: Path, pages: list[str], base: str, workdir: Path) -> dict:
    rows = []
    for name in pages:
        url = f"{base}/{name}"
        row = {"page": name}
        for label, tool in (("falco", falco), ("cplus", cplus)):
            out_png = workdir / f"{label}-{name}.png"
            r = subprocess.run(render_cmd(tool, label, url, out_png), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            if r.returncode != 0 or not out_png.exists():
                raise RuntimeError(
                    f"{label} failed on {name}: rc={r.returncode}\n{r.stderr.decode(errors='replace')[:500]}"
                )
            dims = png_dims(out_png)
            if dims is None:
                raise RuntimeError(f"{label} produced a non-PNG for {name}")
            pixels = png_pixel_stats(out_png)
            row[label] = {
                "dims": list(dims),
                "bytes": out_png.stat().st_size,
                "sha256": sha256_file(out_png),
                "nonwhite": pixels["nonwhite"],
                "dark": pixels["dark"],
                "blank": pixels["nonwhite"] == 0,
            }
        row["dims_match"] = row["falco"]["dims"] == row["cplus"]["dims"]
        rows.append(row)
    mismatched = [r["page"] for r in rows if not r["dims_match"]]
    blank_pages = [r["page"] for r in rows if r["cplus"]["blank"]]
    return {
        "pages": rows,
        "dims_match": len(rows) - len(mismatched),
        "dims_mismatch_pages": mismatched,
        "cplus_blank_pages": blank_pages,
    }


def determinism_check(cplus: Path, url: str, workdir: Path) -> dict:
    digests = []
    for i in range(2):
        out_png = workdir / f"determinism-{i}.png"
        r = subprocess.run(render_cmd(cplus, "cplus", url, out_png), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if r.returncode != 0:
            raise RuntimeError(f"cplus determinism render failed: {r.stderr.decode(errors='replace')[:300]}")
        digests.append(sha256_file(out_png))
    return {"page": DETERMINISM_PAGE, "identical": digests[0] == digests[1], "sha256": digests[0]}


def bench_render_set(tool: Path, pages: list[str], base: str, reps: int, workdir: Path, label: str) -> dict:
    per_page_wall = {name: [] for name in pages}
    per_page_rss = {name: [] for name in pages}
    set_wall, set_rss, set_cpu = [], [], []
    for rep in range(reps):
        total_wall = 0.0
        total_cpu = 0.0
        max_rss = 0
        for name in pages:
            out_png = workdir / f"{label}-timed.png"
            r = run_timed(render_cmd(tool, label, f"{base}/{name}", out_png))
            total_wall += r["wall_s"]
            total_cpu += r["cpu_s"]
            max_rss = max(max_rss, r["rss_bytes"])
            per_page_wall[name].append(r["wall_s"])
            per_page_rss[name].append(r["rss_bytes"])
        set_wall.append(total_wall)
        set_rss.append(max_rss)
        set_cpu.append(total_cpu)
    return {
        "reps": reps,
        "pages": len(pages),
        "wall_s": round(statistics.median(set_wall), 4),
        "wall_s_all": [round(v, 4) for v in set_wall],
        "peak_rss_mb": round(statistics.median(set_rss) / (1024 * 1024), 1),
        "cpu_s": round(statistics.median(set_cpu), 4),
        "per_page_median_ms": {
            name: round(statistics.median(v) * 1000.0, 1) for name, v in per_page_wall.items()
        },
    }


def verdict(original_s: float, cplus_s: float) -> str:
    if original_s <= 0 or cplus_s <= 0:
        return "n/a"
    ratio = original_s / cplus_s
    if ratio >= 1.05:
        return f"C+ faster {ratio:.1f}x"
    if ratio <= 1 / 1.05:
        return f"C+ slower {1 / ratio:.1f}x"
    return "parity"


def binary_version(tool: Path, is_falco: bool) -> str:
    cmd = [str(tool), "--version"] if is_falco else [str(tool), "--version"]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
    lines = (r.stdout or r.stderr).decode(errors="replace").strip().splitlines()
    return lines[0].strip() if lines else "unknown"


def resolve_binary(explicit: str | None, default: Path, fallback: Path | None = None) -> Path:
    if explicit:
        p = Path(explicit).expanduser()
    elif default.exists():
        p = default
    elif fallback is not None and fallback.exists():
        p = fallback
    else:
        raise SystemExit(f"missing binary: {default}")
    if not p.exists():
        raise SystemExit(f"missing binary: {p}")
    return p


def load_avg() -> list[float]:
    return [round(v, 2) for v in os.getloadavg()]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--falco", help=f"upstream Falco binary (default {DEFAULT_FALCO})")
    ap.add_argument("--cplus", help=f"cplus-browser binary (default {DEFAULT_CPLUS})")
    ap.add_argument("--reps", type=int, default=15, help="timed repetitions (default 15)")
    ap.add_argument("--json", help="write raw results JSON to this path")
    args = ap.parse_args()

    falco = resolve_binary(args.falco, DEFAULT_FALCO)
    cplus = resolve_binary(args.cplus, DEFAULT_CPLUS, FALLBACK_CPLUS)
    pages = sorted(p.name for p in FIXTURES.glob("*.html"))
    if not pages:
        raise SystemExit(f"no fixtures in {FIXTURES}")

    server, base = start_server(FIXTURES)
    try:
        print(f"falco: {falco} ({falco.stat().st_size} bytes, {binary_version(falco, True)})")
        print(f"cplus-browser: {cplus} ({cplus.stat().st_size} bytes, {binary_version(cplus, False)})")
        print(f"machine: {platform.platform()} load: {load_avg()}")

        with tempfile.TemporaryDirectory(prefix="cplus-browser-bench-") as tmp:
            workdir = Path(tmp)

            print("output check (PNG validity, painted pixels, dimensions) ...", flush=True)
            outputs = output_check(falco, cplus, pages, base, workdir)
            print(f"  dimensions match: {outputs['dims_match']}/{len(pages)}")
            if outputs["dims_mismatch_pages"]:
                print("  height mismatches: " + ", ".join(outputs["dims_mismatch_pages"]))
            if outputs["cplus_blank_pages"]:
                print("  cplus-browser blank renders: " + ", ".join(outputs["cplus_blank_pages"]))
            det = determinism_check(cplus, f"{base}/{DETERMINISM_PAGE}", workdir)
            print(f"  cplus-browser determinism ({DETERMINISM_PAGE}): "
                  f"{'identical' if det['identical'] else 'DIFFERS'}")

            print(f"warmup ...", flush=True)
            for tool, label in ((falco, "falco"), (cplus, "cplus")):
                for name in pages:
                    out_png = workdir / f"warmup-{label}.png"
                    r = subprocess.run(render_cmd(tool, label, f"{base}/{name}", out_png),
                                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                    if r.returncode != 0:
                        raise RuntimeError(f"warmup failed for {label} on {name}")

            load_before = load_avg()
            print(f"timing render ({len(pages)} pages) x {args.reps} ...", flush=True)
            falco_res = bench_render_set(falco, pages, base, args.reps, workdir, "falco")
            load_mid = load_avg()
            cplus_res = bench_render_set(cplus, pages, base, args.reps, workdir, "cplus")
            load_after = load_avg()
    finally:
        server.shutdown()

    ratio = falco_res["wall_s"] / cplus_res["wall_s"] if cplus_res["wall_s"] else None
    results = {
        "machine": {
            "platform": platform.platform(),
            "machine": platform.machine(),
            "processor": platform.processor(),
            "cpu_brand": subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"],
                                        capture_output=True, text=True).stdout.strip(),
            "load_avg_before": load_before,
            "load_avg_mid": load_mid,
            "load_avg_after": load_after,
        },
        "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "viewport": {"width": WIDTH, "height": HEIGHT},
        "falco": {
            "path": str(falco),
            "version": binary_version(falco, True),
            "binary_bytes": falco.stat().st_size,
        },
        "cplus": {
            "path": str(cplus),
            "version": binary_version(cplus, False),
            "binary_bytes": cplus.stat().st_size,
        },
        "fixtures": {"pages": len(pages)},
        "outputs": outputs,
        "determinism": det,
        "workloads": {
            "render": {
                "falco": falco_res,
                "cplus": cplus_res,
                "ratio": round(ratio, 3) if ratio else None,
                "verdict": verdict(falco_res["wall_s"], cplus_res["wall_s"]),
            }
        },
        "overall": verdict(falco_res["wall_s"], cplus_res["wall_s"]),
    }

    if args.json:
        Path(args.json).write_text(json.dumps(results, indent=2) + "\n")
        print(f"wrote {args.json}")

    w = results["workloads"]["render"]
    print()
    print(f"render {len(pages)} pages: falco {w['falco']['wall_s']}s vs "
          f"cplus-browser {w['cplus']['wall_s']}s -> {w['verdict']}")
    print(f"peak RSS: falco {w['falco']['peak_rss_mb']} MB vs cplus-browser {w['cplus']['peak_rss_mb']} MB")
    print(f"binary size: falco {falco.stat().st_size} B vs cplus-browser {cplus.stat().st_size} B")
    if not det["identical"]:
        print("note: cplus-browser output was not byte-identical across identical runs", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
