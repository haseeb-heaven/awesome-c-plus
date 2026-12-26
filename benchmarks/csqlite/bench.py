#!/usr/bin/env python3
"""Benchmark csqlite against Python's bundled sqlite3 module.

The csqlite side is a C program linked against the csqlite library object
(apps/csqlite/bin/csqlite.o) that drives the same workload through the public
C API with prepared statements.  The baseline is CPython's sqlite3 doing the
identical SQL in-process.

Usage:
    python3 benchmarks/csqlite/bench.py [--rows 5000] [--runs 3] [--write]

--write refreshes benchmarks/csqlite/results.md from the measured numbers.
"""
import argparse
import json
import os
import platform
import shutil
import sqlite3
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "csqlite"
HERE = Path(__file__).resolve().parent
RESULTS = HERE / "results.md"
BUILD = HERE / "build"

TESTS = [
    ("bulk_insert", "bulk insert N rows in one transaction"),
    ("autocommit_insert", "autocommit insert (one fsync per row)"),
    ("indexed_point_lookup", "SELECT by indexed TEXT column (prepared, N lookups)"),
    ("indexed_range_count", "SELECT count(*) by indexed INTEGER column (200 queries)"),
    ("scan_aggregate", "full scan SELECT count(*), sum(score)"),
    ("rowid_point_lookup", "SELECT by INTEGER PRIMARY KEY (prepared, N lookups)"),
    ("indexed_update", "UPDATE ... WHERE id = ? (N rows, one transaction)"),
]


def ensure_built():
    obj = PROJECT / "bin" / "csqlite.o"
    if obj.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)


def build_runner():
    BUILD.mkdir(parents=True, exist_ok=True)
    exe = BUILD / "bench_runner"
    runtime = os.environ.get("CSQLITE_CPLUS_RUNTIME") or os.path.expanduser(
        "~/.capy/work/cplus-sdk-0.4.0/lib/libcplus_runtime.a")
    if not os.path.isfile(runtime):
        sys.exit("C+ runtime archive not found; set CSQLITE_CPLUS_RUNTIME to libcplus_runtime.a")
    cmd = [
        "cc", "-O2", "-I", str(PROJECT / "src"), str(HERE / "bench_runner.c"),
        str(PROJECT / "bin" / "csqlite.o"), runtime, "-o", str(exe),
    ]
    subprocess.run(cmd, check=True)
    return exe


def run_c(exe, rows):
    db = str(BUILD / "c_bench.db")
    p = subprocess.run([str(exe), db, str(rows)], check=True, capture_output=True, text=True)
    out = {}
    for line in p.stdout.splitlines():
        line = line.strip()
        if not line:
            continue
        rec = json.loads(line)
        out[rec["test"]] = rec["ms"]
    return out


def run_python(rows):
    db = str(BUILD / "py_bench.db")
    for suffix in ("", "-journal"):
        try:
            os.remove(db + suffix)
        except FileNotFoundError:
            pass
    conn = sqlite3.connect(db, isolation_level=None)
    conn.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, grp INTEGER, name TEXT, score REAL)")
    conn.execute("CREATE INDEX idx_items_name ON items(name)")
    conn.execute("CREATE INDEX idx_items_grp ON items(grp)")
    out = {}

    ins = "INSERT INTO items (grp, name, score) VALUES (?, ?, ?)"
    conn.execute("BEGIN")
    t0 = time.perf_counter()
    data = [(i % 20, f"user_{i:05d}", ((i * 37) % 1000) / 10.0) for i in range(rows)]
    conn.executemany(ins, data)
    conn.execute("COMMIT")
    out["bulk_insert"] = (time.perf_counter() - t0) * 1000

    auto_n = max(20, min(200, rows // 25))
    t0 = time.perf_counter()
    for i in range(auto_n):
        conn.execute(ins, (i % 20, f"auto_{i:05d}", 1.5))
    out["autocommit_insert"] = (time.perf_counter() - t0) * 1000

    cur_sql = "SELECT score FROM items WHERE name = ?"
    t0 = time.perf_counter()
    acc = 0.0
    for i in range(rows):
        k = (i * 7919) % rows
        r = conn.execute(cur_sql, (f"user_{k:05d}",)).fetchone()
        acc += r[0]
    out["indexed_point_lookup"] = (time.perf_counter() - t0) * 1000

    t0 = time.perf_counter()
    for i in range(200):
        conn.execute("SELECT count(*) FROM items WHERE grp = ?", (i % 20,)).fetchone()
    out["indexed_range_count"] = (time.perf_counter() - t0) * 1000

    conn.execute("SELECT count(*), sum(score) FROM items").fetchone()
    t0 = time.perf_counter()
    for _ in range(3):
        conn.execute("SELECT count(*), sum(score) FROM items").fetchone()
    out["scan_aggregate"] = (time.perf_counter() - t0) * 1000 / 3

    t0 = time.perf_counter()
    for i in range(rows):
        k = ((i * 7919) % rows) + 1
        r = conn.execute("SELECT name, score FROM items WHERE id = ?", (k,)).fetchone()
        acc += r[1]
    out["rowid_point_lookup"] = (time.perf_counter() - t0) * 1000

    t0 = time.perf_counter()
    conn.execute("BEGIN")
    for i in range(rows):
        conn.execute("UPDATE items SET score = score + 1 WHERE id = ?", (i + 1,))
    conn.execute("COMMIT")
    out["indexed_update"] = (time.perf_counter() - t0) * 1000

    conn.close()
    if acc < 0:
        print("")
    return out


def median_run(fn, runs):
    samples = [fn() for _ in range(runs)]
    keys = samples[0].keys()
    return {k: statistics.median(s[k] for s in samples) for k in keys}


def fmt_ms(ms):
    return f"{ms:,.2f}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rows", type=int, default=5000)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()

    ensure_built()
    exe = build_runner()
    c_res = median_run(lambda: run_c(exe, args.rows), args.runs)
    py_res = median_run(lambda: run_python(args.rows), args.runs)

    lines = []
    lines.append("| Test | csqlite ms | sqlite3 (Python) ms | csqlite / sqlite3 |")
    lines.append("| --- | ---: | ---: | ---: |")
    ratios = []
    for key, _desc in TESTS:
        c_ms = c_res[key]
        p_ms = py_res[key]
        ratio = c_ms / p_ms if p_ms else float("nan")
        ratios.append(ratio)
        lines.append(f"| `{key}` | {fmt_ms(c_ms)} | {fmt_ms(p_ms)} | {ratio:.2f}x |")
    table = "\n".join(lines)
    print(table)

    if args.write:
        host = f"arm64 / macOS {platform.mac_ver()[0]} / Python {platform.python_version()} / sqlite3 {sqlite3.sqlite_version}"
        geo = statistics.geometric_mean(ratios)
        worst = max(range(len(ratios)), key=lambda i: ratios[i])
        best = min(range(len(ratios)), key=lambda i: ratios[i])
        doc = []
        doc.append("# csqlite — measured results\n")
        doc.append("Generated by `python3 benchmarks/csqlite/bench.py --write`.")
        doc.append("Numbers are medians of 3 runs on the machine named below; re-run to refresh.\n")
        doc.append(f"- {args.rows:,} rows in a table with a TEXT index and an INTEGER index; "
                   "prepared statements with bound parameters on both sides")
        doc.append(f"- csqlite: C runner linked against `apps/csqlite/bin/csqlite.o` (in-process C API, no CLI startup)")
        doc.append(f"- baseline: CPython `sqlite3` module doing the same SQL in-process")
        doc.append(f"- Host: {host}\n")
        doc.append("## Measured times\n")
        doc.append(table)
        doc.append("")
        doc.append("## Reading the numbers\n")
        doc.append(f"- Per-operation ratio (csqlite / sqlite3), geometric mean across the 7 tests: **{geo:.2f}x**.")
        doc.append(f"- Fastest relative to sqlite3: `{TESTS[best][0]}` at **{ratios[best]:.2f}x** "
                   f"({'faster' if ratios[best] < 1 else 'slower'}); slowest: `{TESTS[worst][0]}` at "
                   f"**{ratios[worst]:.2f}x** ({'slower' if ratios[worst] > 1 else 'faster'}).")
        doc.append("- Both sides use a rollback-journal database on the same disk (default settings); "
                   "the autocommit test pays one fsync per row on both sides.")
        slower_n = sum(1 for r in ratios if r > 1)
        faster_n = len(ratios) - slower_n
        doc.append(f"- csqlite is slower than sqlite3 on {slower_n} of {len(ratios)} tests and faster "
                   f"on {faster_n} — the numbers above are the measured result of a first release, "
                   "not a parity claim; sqlite3 has decades of planner and pager tuning.\n")
        doc.append("## Test list\n")
        for key, desc in TESTS:
            doc.append(f"- `{key}` — {desc}")
        doc.append("")
        doc.append("Re-run: `python3 benchmarks/csqlite/bench.py` (add `--write` to refresh this file).\n")
        RESULTS.write_text("\n".join(doc))
        print(f"wrote {RESULTS}")


if __name__ == "__main__":
    main()
