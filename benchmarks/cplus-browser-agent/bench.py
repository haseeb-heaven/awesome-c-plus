#!/usr/bin/env python3
"""Benchmark cplus-browser-agent against upstream blood-browser on the same local fixtures.

Both binaries are driven through the same CLI surface (html / text / screenshot)
against the same saved pages served from a loopback HTTP server, using the
workload shape of upstream's bench/ (crawl N pages, wall time + peak RSS).

Before timing, html and text output for every fixture page is digest-checked
between the two tools; a mismatch aborts unless --allow-mismatch is passed.

Usage:
    python3 benchmarks/cplus-browser-agent/bench.py [--reps N] [--json PATH]

Exit codes: 0 ok, 1 missing binary / benchmark failure, 2 digest mismatch.
"""
from __future__ import annotations

import argparse
import hashlib
import http.server
import json
import os
import platform
import re
import statistics
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from pathlib import Path
from urllib.parse import urljoin, urlparse

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = Path(__file__).resolve().parent / "fixtures"
DEFAULT_BLOOD = Path.home() / ".capy" / "work" / "blood-bin" / "blood-browser"
DEFAULT_CPLUS = ROOT / "apps" / "cplus-browser-agent" / "dist" / "cplus-browser-agent-macos-arm64"
FALLBACK_CPLUS = ROOT / "apps" / "cplus-browser-agent" / "bin" / "cplus-browser-agent"

CRAWL_MAX_PAGES = 10
SCREENSHOT_PAGE = "p07.html"
HREF_RE = re.compile(r'href\s*=\s*"([^"]+)"', re.I)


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


def run_capture(cmd: list[str]) -> bytes:
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode != 0:
        raise RuntimeError(
            f"command failed ({r.returncode}): {' '.join(cmd)}\n{r.stderr.decode(errors='replace')[:500]}"
        )
    return r.stdout


def run_timed(cmd: list[str], stdout_path: Path | None = None) -> dict:
    t0 = time.perf_counter()
    out = open(stdout_path, "wb") if stdout_path else open(os.devnull, "wb")
    try:
        p = subprocess.Popen(cmd, stdout=out, stderr=subprocess.PIPE)
        _, status, ru = os.wait4(p.pid, 0)
        err = p.stderr.read() if p.stderr else b""
        if p.stderr:
            p.stderr.close()
    finally:
        out.close()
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


def canon(data: bytes) -> bytes:
    return data.replace(b"\r\n", b"\n").rstrip()


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def digest_check(blood: Path, cplus: Path, pages: list[str], base: str) -> dict:
    report = {}
    for command in ("html", "text"):
        match = 0
        mismatches = []
        for name in pages:
            url = f"{base}/{name}"
            a = canon(run_capture([str(blood), command, url]))
            b = canon(run_capture([str(cplus), command, url]))
            if a == b:
                match += 1
            else:
                mismatches.append(
                    {
                        "page": name,
                        "blood_sha256": sha256(a),
                        "cplus_sha256": sha256(b),
                        "blood_bytes": len(a),
                        "cplus_bytes": len(b),
                    }
                )
        report[command] = {"pages": len(pages), "match": match, "mismatches": mismatches}
    return report


def png_dims(path: Path) -> tuple[int, int] | None:
    data = path.read_bytes()
    if len(data) < 24 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        return None
    return int.from_bytes(data[16:20], "big"), int.from_bytes(data[20:24], "big")


def png_pixel_stats(path: Path) -> dict:
    """Decode an RGBA8/RGB8 PNG and count non-white and dark pixels."""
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
    return {
        "pixels": width * height,
        "nonwhite": nonwhite,
        "dark": dark,
    }


def bench_page_set(tool: Path, command: str, pages: list[str], base: str, reps: int) -> dict:
    wall, rss, cpu = [], [], []
    for _ in range(reps):
        set_wall = 0.0
        set_rss = 0
        set_cpu = 0.0
        for name in pages:
            r = run_timed([str(tool), command, f"{base}/{name}"])
            set_wall += r["wall_s"]
            set_rss = max(set_rss, r["rss_bytes"])
            set_cpu += r["cpu_s"]
        wall.append(set_wall)
        rss.append(set_rss)
        cpu.append(set_cpu)
    return {
        "reps": reps,
        "wall_s": round(statistics.median(wall), 4),
        "peak_rss_mb": round(statistics.median(rss) / (1024 * 1024), 1),
        "cpu_s": round(statistics.median(cpu), 4),
        "pages": len(pages),
    }


def discover_crawl(tool: Path, base: str, limit: int) -> list[str]:
    """Breadth-first crawl from /index.html, following links seen in html output."""
    start = f"{base}/index.html"
    queue, seen, visited = [start], {start}, []
    while queue and len(visited) < limit:
        url = queue.pop(0)
        visited.append(url)
        html = run_capture([str(tool), "html", url]).decode("utf-8", errors="replace")
        for href in HREF_RE.findall(html):
            target = urljoin(url, href)
            parsed = urlparse(target)
            if parsed.netloc != urlparse(base).netloc:
                continue
            if not parsed.path.endswith(".html"):
                continue
            clean = f"{base}{parsed.path}"
            if clean not in seen:
                seen.add(clean)
                queue.append(clean)
    return visited


def bench_crawl(tool: Path, urls: list[str], reps: int) -> dict:
    wall, rss, cpu = [], [], []
    for _ in range(reps):
        set_wall, set_rss, set_cpu = 0.0, 0, 0.0
        for url in urls:
            r = run_timed([str(tool), "html", url])
            set_wall += r["wall_s"]
            set_rss = max(set_rss, r["rss_bytes"])
            set_cpu += r["cpu_s"]
        wall.append(set_wall)
        rss.append(set_rss)
        cpu.append(set_cpu)
    return {
        "reps": reps,
        "wall_s": round(statistics.median(wall), 4),
        "peak_rss_mb": round(statistics.median(rss) / (1024 * 1024), 1),
        "cpu_s": round(statistics.median(cpu), 4),
        "pages": len(urls),
    }


def bench_screenshot(tool: Path, url: str, reps: int, workdir: Path) -> dict:
    out_png = workdir / f"{tool.name}.png"
    wall, rss, cpu = [], [], []
    for _ in range(reps):
        r = run_timed([str(tool), "screenshot", url, "-o", str(out_png)])
        wall.append(r["wall_s"])
        rss.append(r["rss_bytes"])
        cpu.append(r["cpu_s"])
    dims = png_dims(out_png) if out_png.exists() else None
    if dims is None:
        raise RuntimeError(f"{tool.name} did not produce a valid PNG screenshot")
    return {
        "reps": reps,
        "wall_s": round(statistics.median(wall), 4),
        "peak_rss_mb": round(statistics.median(rss) / (1024 * 1024), 1),
        "cpu_s": round(statistics.median(cpu), 4),
        "png_dims": list(dims),
        "png_bytes": out_png.stat().st_size,
        "png_pixels": png_pixel_stats(out_png),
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


def binary_version(tool: Path) -> str:
    r = subprocess.run([str(tool), "version"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
    text = (r.stdout or r.stderr).decode(errors="replace").strip().splitlines()
    return text[0].strip() if text else "unknown"


def resolve_binary(explicit: str | None, default: Path) -> Path:
    if explicit:
        p = Path(explicit).expanduser()
    elif default.exists():
        p = default
    elif FALLBACK_CPLUS.exists():
        p = FALLBACK_CPLUS
    else:
        raise SystemExit(f"missing binary: {default} (pass --cplus/--blood)")
    if not p.exists():
        raise SystemExit(f"missing binary: {p}")
    return p


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--blood", help=f"blood-browser binary (default {DEFAULT_BLOOD})")
    ap.add_argument("--cplus", help=f"cplus-browser-agent binary (default {DEFAULT_CPLUS})")
    ap.add_argument("--reps", type=int, default=7, help="timed repetitions per workload (default 7)")
    ap.add_argument("--crawl-reps", type=int, default=5, help="timed repetitions for the crawl (default 5)")
    ap.add_argument("--json", help="write raw results JSON to this path")
    ap.add_argument("--allow-mismatch", action="store_true",
                    help="time anyway when html/text digests differ (reported as a failure in results)")
    args = ap.parse_args()

    blood = resolve_binary(args.blood, DEFAULT_BLOOD)
    cplus = resolve_binary(args.cplus, DEFAULT_CPLUS)
    pages = sorted(p.name for p in FIXTURES.glob("*.html"))
    if not pages:
        raise SystemExit(f"no fixtures in {FIXTURES}")

    server, base = start_server(FIXTURES)
    try:
        print(f"blood-browser: {blood} ({blood.stat().st_size} bytes, {binary_version(blood)})")
        print(f"cplus-browser-agent: {cplus} ({cplus.stat().st_size} bytes, {binary_version(cplus)})")

        print("digest check (html/text) ...", flush=True)
        digests = digest_check(blood, cplus, pages, base)
        for cmd, d in digests.items():
            print(f"  {cmd}: {d['match']}/{d['pages']} identical")
            for m in d["mismatches"][:5]:
                print(f"    MISMATCH {m['page']}: blood={m['blood_bytes']}B cplus={m['cplus_bytes']}B")
        mismatched = any(d["match"] != d["pages"] for d in digests.values())
        if mismatched and not args.allow_mismatch:
            print("digest mismatch — refusing to time (pass --allow-mismatch to override)", file=sys.stderr)
            return 2

        with tempfile.TemporaryDirectory(prefix="cplus-browser-bench-") as tmp:
            tmpdir = Path(tmp)
            crawl_urls = discover_crawl(blood, base, CRAWL_MAX_PAGES)
            cplus_urls = discover_crawl(cplus, base, CRAWL_MAX_PAGES)
            crawl_parity = crawl_urls == cplus_urls
            if not crawl_parity:
                print(f"crawl link discovery differs: blood={crawl_urls} cplus={cplus_urls}", file=sys.stderr)
                crawl_urls = crawl_urls[: len(cplus_urls)] or crawl_urls

            workloads = {}
            for command in ("html", "text"):
                print(f"timing {command} over {len(pages)} pages x {args.reps} ...", flush=True)
                workloads[command] = {
                    "blood": bench_page_set(blood, command, pages, base, args.reps),
                    "cplus": bench_page_set(cplus, command, pages, base, args.reps),
                }

            print(f"timing screenshot ({SCREENSHOT_PAGE}) x {args.reps} ...", flush=True)
            shot_url = f"{base}/{SCREENSHOT_PAGE}"
            workloads["screenshot"] = {
                "blood": bench_screenshot(blood, shot_url, args.reps, tmpdir),
                "cplus": bench_screenshot(cplus, shot_url, args.reps, tmpdir),
            }

            print(f"timing crawl ({len(crawl_urls)} pages) x {args.crawl_reps} ...", flush=True)
            workloads["crawl"] = {
                "blood": bench_crawl(blood, crawl_urls, args.crawl_reps),
                "cplus": bench_crawl(cplus, crawl_urls, args.crawl_reps),
            }
    finally:
        server.shutdown()

    for name, w in workloads.items():
        w["verdict"] = verdict(w["blood"]["wall_s"], w["cplus"]["wall_s"])
        w["ratio"] = round(w["blood"]["wall_s"] / w["cplus"]["wall_s"], 3) if w["cplus"]["wall_s"] else None

    ratios = [w["ratio"] for w in workloads.values() if w["ratio"]]
    geo = statistics.geometric_mean(ratios) if ratios else float("nan")
    overall = verdict(geo, 1.0) if ratios else "n/a"
    shot_dims = {
        "blood": workloads["screenshot"]["blood"]["png_dims"],
        "cplus": workloads["screenshot"]["cplus"]["png_dims"],
    }
    shot_dims["match"] = shot_dims["blood"] == shot_dims["cplus"]

    results = {
        "machine": {
            "platform": platform.platform(),
            "machine": platform.machine(),
            "processor": platform.processor(),
        },
        "date": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "blood": {
            "path": str(blood),
            "version": binary_version(blood),
            "binary_bytes": blood.stat().st_size,
        },
        "cplus": {
            "path": str(cplus),
            "version": binary_version(cplus),
            "binary_bytes": cplus.stat().st_size,
        },
        "fixtures": {"pages": len(pages), "crawl_pages": len(crawl_urls), "crawl_parity": crawl_parity},
        "digests": digests,
        "screenshot_dims": shot_dims,
        "workloads": workloads,
        "geomean_ratio": round(geo, 3),
        "overall": overall,
    }

    print()
    print(f"{'Workload':<24}{'blood (s)':>11}{'cplus (s)':>11}{'ratio':>8}  {'verdict'}")
    for name, w in workloads.items():
        print(f"{name:<24}{w['blood']['wall_s']:>11.4f}{w['cplus']['wall_s']:>11.4f}"
              f"{w['ratio']:>8.2f}  {w['verdict']}")
    print(f"\nGeometric mean speed ratio (blood / cplus): {geo:.2f}x — {overall}")
    print(f"Binary size: blood {blood.stat().st_size/1048576:.1f} MB, cplus {cplus.stat().st_size/1048576:.1f} MB")
    print(f"Peak RSS (MB): html blood {workloads['html']['blood']['peak_rss_mb']} / cplus "
          f"{workloads['html']['cplus']['peak_rss_mb']}; crawl blood {workloads['crawl']['blood']['peak_rss_mb']} / "
          f"cplus {workloads['crawl']['cplus']['peak_rss_mb']}")

    if args.json:
        Path(args.json).write_text(json.dumps(results, indent=2) + "\n")
        print(f"\nwrote {args.json}")
    return 0 if not mismatched else 3


if __name__ == "__main__":
    raise SystemExit(main())
