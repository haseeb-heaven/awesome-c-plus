#!/usr/bin/env python3
"""Benchmarks for smoo.

Measures, on this machine:
  * release binary size
  * headless core selftest wall time
  * piece-table buffer latency on generated 500 KB and 5 MB documents
    (open, per-keystroke insert and delete, find/count, undo-all, line
    lookup, memory footprint)
  * simulated per-frame UI work on the same documents (visible-row build +
    syntax classification, caret moves through the line index, cached find,
    initial stats)
  * a 5 MB file opened, rendered and written to PNG through the real UI
  * a Python reference scan of the same 5 MB file for the match-count
    baseline used in the root README table

Writes benchmarks/smoo/results.json and prints markdown tables.
"""
import json
import os
import platform
import random
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "smoo"
BIN = PROJECT / "bin" / "smoo"
OUT = Path(__file__).resolve().parent / "results.json"

WORDS = ["alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu"]
NEEDLE = "the piece"


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def make_doc(path: Path, approx_bytes: int) -> int:
    random.seed(7)
    lines = []
    total = 0
    i = 0
    while total < approx_bytes:
        n = random.randint(6, 14)
        line = " ".join(random.choice(WORDS) for _ in range(n)) + ("" if i % 7 else " " + NEEDLE)
        lines.append(line)
        total += len(line) + 1
        i += 1
    path.write_text("\n".join(lines) + "\n")
    return i


def bench_one(path: Path, iterations: int, rounds: int = 3) -> dict:
    best = None
    for _ in range(rounds):
        r = run([str(BIN), "--bench", str(path), str(iterations)], timeout=300)
        if r.returncode != 0:
            raise SystemExit(r.stderr)
        data = json.loads(r.stdout)
        if best is None or data["insert_us_avg"] + data["delete_us_avg"] < best["insert_us_avg"] + best["delete_us_avg"]:
            best = data
    return best


def bench_ui_one(path: Path, frames: int, rounds: int = 3) -> dict:
    best = None
    for _ in range(rounds):
        r = run([str(BIN), "--bench-ui", str(path), str(frames)], timeout=300)
        if r.returncode != 0:
            raise SystemExit(r.stderr)
        data = json.loads(r.stdout)
        if best is None or data["rows_per_frame_ms"] < best["rows_per_frame_ms"]:
            best = data
    return best


def cplus_scan_ms(path: Path, rounds: int = 5) -> float:
    best = 1e9
    for _ in range(rounds):
        r = run([str(BIN), "--bench", str(path), "50"], timeout=300)
        if r.returncode != 0:
            raise SystemExit(r.stderr)
        best = min(best, json.loads(r.stdout)["count_ms"])
    return best


def python_scan_baseline(path: Path, rounds: int = 5) -> float:
    text = path.read_text()
    best = 1e9
    for _ in range(rounds):
        t0 = time.perf_counter()
        low = text.lower()
        count = 0
        i = 0
        while True:
            i = low.find(NEEDLE, i)
            if i < 0:
                break
            count += 1
            i += 1
        dt = time.perf_counter() - t0
        best = min(best, dt)
    return best


def screenshot_ms(path: Path, out: Path) -> float:
    t0 = time.perf_counter()
    r = run([str(BIN), "--screenshot", str(out), "large", str(path)], timeout=300)
    ms = (time.perf_counter() - t0) * 1000.0
    if r.returncode != 0:
        raise SystemExit(r.stderr)
    return ms


def main() -> int:
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(r.stderr)

    out = {
        "host": platform.platform(),
        "arch": platform.machine(),
        "binary_bytes": BIN.stat().st_size,
    }

    times = []
    for _ in range(5):
        t0 = time.perf_counter()
        r = run([str(BIN), "--selftest"])
        times.append((time.perf_counter() - t0) * 1000.0)
        assert r.returncode == 0 and "SELFTEST PASS" in r.stdout, r.stdout + r.stderr
    out["selftest_ms_median"] = round(sorted(times)[len(times) // 2], 1)
    out["selftest_tests"] = int(r.stdout.strip().splitlines()[-1].split()[-1].split("/")[0])

    tmpdir = Path(os.environ.get("TMPDIR", "/tmp"))
    small = tmpdir / "smoo_bench_small.txt"
    big = tmpdir / "smoo_bench_5mb.txt"
    make_doc(small, 500_000)
    make_doc(big, 5_000_000)
    out["small"] = bench_one(small, 500)
    out["large"] = bench_one(big, 300)
    out["small_ui"] = bench_ui_one(small, 60)
    out["large_ui"] = bench_ui_one(big, 60)
    out["python_scan_5mb_s"] = round(python_scan_baseline(big), 5)
    out["python_scan_5mb_rounds"] = 5
    out["cplus_scan_5mb_s"] = round(cplus_scan_ms(big) / 1000.0, 5)
    out["cplus_scan_5mb_rounds"] = 5
    shot = tmpdir / "smoo_bench_shot.png"
    out["shot_ms_5mb"] = round(screenshot_ms(big, shot), 1)
    shot.unlink(missing_ok=True)
    small.unlink(missing_ok=True)
    big.unlink(missing_ok=True)

    OUT.write_text(json.dumps(out, indent=2) + "\n")
    l = out["large"]
    s = out["small"]
    lu = out["large_ui"]
    su = out["small_ui"]
    print(f"binary:        {out['binary_bytes'] / 1024:.0f} KiB")
    print(f"selftest:      {out['selftest_ms_median']} ms ({out['selftest_tests']} checks)")
    print(f"5 MB open+frame+PNG: {out['shot_ms_5mb']} ms")
    print()
    print("| Metric | 500 KB | 5 MB |")
    print("| --- | ---: | ---: |")
    rows = [
        ("Document size (bytes)", "bytes"),
        ("Lines", "lines"),
        ("Open (load + piece table) ms", "open_ms"),
        ("Insert per keystroke (us)", "insert_us_avg"),
        ("Delete per keystroke (us)", "delete_us_avg"),
        ("Find (count + first hit) us", "find_us_avg"),
        ("Count matches ms", "count_ms"),
        ("Undo all ms", "undo_all_ms"),
        ("200 line lookups ms", "line_of_200_ms"),
        ("Resident memory KB", "rss_end_kb"),
    ]
    for label, key in rows:
        print(f"| {label} | {s[key]} | {l[key]} |")
    print()
    print("| UI simulation | 500 KB | 5 MB |")
    print("| --- | ---: | ---: |")
    ui_rows = [
        ("Visible rows + highlight per frame (ms)", "rows_per_frame_ms"),
        ("Caret move through line index (us)", "cursor_us"),
        ("Cached find (us)", "find_cached_us"),
        ("Initial document stats (ms)", "stats_ms"),
    ]
    for label, key in ui_rows:
        print(f"| {label} | {su[key]} | {lu[key]} |")
    print()
    verdict_c = out["cplus_scan_5mb_s"]
    verdict_p = out["python_scan_5mb_s"]
    ratio = verdict_c / verdict_p if verdict_p > 0 else 0
    print(f"5 MB match-count scan: Python {verdict_p:.5f} s vs C+ {verdict_c:.5f} s (C+ slower {ratio:.1f}x)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
