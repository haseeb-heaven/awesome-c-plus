#!/usr/bin/env python3
"""Benchmark cleveldb against SQLite 3 (Python's stdlib sqlite3) on this machine.

Workloads:
  1. engine (in-process)  - cleveldb bench: bulk write, random gets, scans, reopen, compact
  2. bulk load            - cleveldb import --no-sync vs sqlite3 executemany + VACUUM
  3. random point reads   - cleveldb session (one process, 50k gets) vs sqlite3
  4. ordered full scan    - cleveldb scan --keys-only vs sqlite3 SELECT ORDER BY
  5. disk footprint       - database directory bytes after compaction vs sqlite file size

Usage:
    python3 benchmarks/cleveldb/bench.py [--entries N] [--value-size V] [--gets G] [--write]

--write refreshes benchmarks/cleveldb/results.md from the measured numbers.
"""
import argparse
import json
import os
import platform
import random
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cleveldb"
BIN = PROJECT / "bin" / "cleveldb"
SRC = PROJECT / "src"
RESULTS = Path(__file__).resolve().parent / "results.md"


def ensure_binary():
    need = not BIN.exists()
    if not need:
        m = BIN.stat().st_mtime
        need = any(p.stat().st_mtime > m for p in SRC.glob("cldb.*"))
    if need:
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=str(PROJECT))


def run(args, timeout=1200):
    t0 = time.perf_counter()
    p = subprocess.run([str(BIN)] + [str(a) for a in args], stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, timeout=timeout)
    dt = time.perf_counter() - t0
    if p.returncode != 0:
        raise RuntimeError(f"cleveldb {' '.join(map(str, args))} failed: {p.stderr.decode()}")
    return dt, p.stdout.decode("utf-8", "replace")


def dir_bytes(path):
    total = 0
    for root, _dirs, files in os.walk(path):
        for f in files:
            total += os.path.getsize(os.path.join(root, f))
    return total


def make_batch_file(path, entries, value_size):
    v = ("abcdefghijklmnopqrstuvwxyz" * ((value_size // 26) + 1))[:value_size]
    with open(path, "w") as f:
        for i in range(entries):
            f.write(f"put key{i:08d} {v}\n")


def bench_engine(entries, value_size, gets, workdir):
    p = subprocess.run([str(BIN), "bench", os.path.join(workdir, "engine"), "--entries", str(entries),
                        "--value-size", str(value_size), "--gets", str(gets), "--json"],
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True, timeout=3600)
    return json.loads(p.stdout.decode())


def bench_bulk_load(entries, value_size, workdir):
    batch = os.path.join(workdir, "load.txt")
    make_batch_file(batch, entries, value_size)
    result = {}

    dbdir = os.path.join(workdir, "db")
    run(["init", dbdir])
    t_import, _ = run(["import", dbdir, batch, "--chunk", "1000", "--no-sync"])
    t_compact, _ = run(["compact", dbdir])
    _, stats_out = run(["stats", dbdir, "--json"])
    stats = json.loads(stats_out)
    db_bytes = dir_bytes(dbdir)
    glibc_dir = os.path.join(workdir, "glibc")  # unused placeholder to keep temp layout obvious
    del glibc_dir
    # sqlite
    sq = os.path.join(workdir, "bench.sqlite")
    if os.path.exists(sq):
        os.remove(sq)
    con = sqlite3.connect(sq)
    con.execute("PRAGMA journal_mode=OFF")
    con.execute("PRAGMA synchronous=OFF")
    con.execute("CREATE TABLE kv (k TEXT PRIMARY KEY, v BLOB)")
    v = ("abcdefghijklmnopqrstuvwxyz" * ((value_size // 26) + 1))[:value_size].encode()
    rows = ((f"key{i:08d}", v) for i in range(entries))
    con.execute("BEGIN")
    t0 = time.perf_counter()
    con.executemany("INSERT INTO kv VALUES (?, ?)", rows)
    con.commit()
    t_sqlite_insert = time.perf_counter() - t0
    t0 = time.perf_counter()
    con.execute("VACUUM")
    t_sqlite_vacuum = time.perf_counter() - t0
    con.close()
    sqlite_bytes = os.path.getsize(sq)
    result["cleveldb"] = {
        "import_s": t_import,
        "compact_s": t_compact,
        "total_s": t_import + t_compact,
        "entries_per_s": entries / (t_import + t_compact),
        "mb_per_s": entries * value_size / (1024 * 1024) / (t_import + t_compact),
        "bytes": db_bytes,
        "stats": stats,
    }
    result["sqlite"] = {
        "insert_s": t_sqlite_insert,
        "vacuum_s": t_sqlite_vacuum,
        "total_s": t_sqlite_insert + t_sqlite_vacuum,
        "entries_per_s": entries / (t_sqlite_insert + t_sqlite_vacuum),
        "mb_per_s": entries * value_size / (1024 * 1024) / (t_sqlite_insert + t_sqlite_vacuum),
        "bytes": sqlite_bytes,
    }
    return result


def bench_point_reads(entries, gets, workdir, dbdir):
    rng = random.Random(12345)
    keys = [f"key{rng.randrange(entries):08d}" for _ in range(gets)]
    payload = "".join(f"get {k}\n" for k in keys).encode()
    t0 = time.perf_counter()
    p = subprocess.run([str(BIN), "session", dbdir], input=payload, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, timeout=3600)
    t_clevel = time.perf_counter() - t0
    if p.returncode != 0:
        raise RuntimeError(p.stderr.decode())
    got = p.stdout.decode().splitlines()
    clevel_hits = sum(1 for line in got if line and not line.startswith("ERR"))

    sq = os.path.join(workdir, "bench.sqlite")
    con = sqlite3.connect(sq)
    cur = con.cursor()
    t0 = time.perf_counter()
    hits = 0
    for k in keys:
        row = cur.execute("SELECT v FROM kv WHERE k = ?", (k,)).fetchone()
        if row is not None:
            hits += 1
    t_sqlite = time.perf_counter() - t0
    con.close()
    return {
        "gets": gets,
        "cleveldb_s": t_clevel,
        "cleveldb_ops": gets / t_clevel,
        "cleveldb_hits": clevel_hits,
        "sqlite_s": t_sqlite,
        "sqlite_ops": gets / t_sqlite,
        "sqlite_hits": hits,
    }


def bench_scan(entries, workdir, dbdir):
    t_clevel, out = run(["scan", dbdir, "--keys-only"])
    clevel_n = len(out.splitlines())
    sq = os.path.join(workdir, "bench.sqlite")
    con = sqlite3.connect(sq)
    t0 = time.perf_counter()
    n = 0
    for _row in con.execute("SELECT k FROM kv ORDER BY k"):
        n += 1
    t_sqlite = time.perf_counter() - t0
    con.close()
    return {
        "entries": entries,
        "cleveldb_s": t_clevel,
        "cleveldb_rows": clevel_n,
        "cleveldb_rows_per_s": clevel_n / t_clevel,
        "sqlite_s": t_sqlite,
        "sqlite_rows": n,
        "sqlite_rows_per_s": n / t_sqlite,
    }


def fmt_ms(sec):
    return f"{sec * 1000:.1f} ms"


def render_markdown(data, args):
    eng = data["engine"]
    bulk = data["bulk"]
    reads = data["reads"]
    scan = data["scan"]
    c = bulk["cleveldb"]
    s = bulk["sqlite"]
    ratio_load = c["entries_per_s"] / s["entries_per_s"] if s["entries_per_s"] > 0 else 0
    if ratio_load >= 1.0:
        load_phrase = (f"cleveldb is **{ratio_load:.2f}x faster** than sqlite3 on bulk load "
                       f"(import {c['import_s']:.2f} s + compact {c['compact_s']:.2f} s vs "
                       f"insert {s['insert_s']:.2f} s + VACUUM {s['vacuum_s']:.2f} s)")
    else:
        slower = c["total_s"] / s["total_s"] if s["total_s"] > 0 else 0
        load_phrase = (f"cleveldb is **{slower:.2f}x slower** than sqlite3 on bulk load "
                       f"(import {c['import_s']:.2f} s + compact {c['compact_s']:.2f} s vs "
                       f"insert {s['insert_s']:.2f} s + VACUUM {s['vacuum_s']:.2f} s; "
                       f"throughput ratio {c['entries_per_s'] / s['entries_per_s']:.2f}x)")
    ratio_read = reads["cleveldb_ops"] / reads["sqlite_ops"] if reads["sqlite_ops"] > 0 else 0
    if ratio_read >= 1.0:
        read_phrase = f"cleveldb is **{ratio_read:.2f}x faster** on random point reads"
    else:
        read_phrase = (f"cleveldb is **{1 / ratio_read:.2f}x slower** on random point reads "
                       f"(throughput ratio {ratio_read:.2f}x)")
    ratio_scan = scan["cleveldb_rows_per_s"] / scan["sqlite_rows_per_s"] if scan["sqlite_rows_per_s"] > 0 else 0
    if ratio_scan >= 1.0:
        scan_phrase = f"cleveldb is **{ratio_scan:.2f}x faster** on the ordered full scan"
    else:
        scan_phrase = (f"cleveldb is **{1 / ratio_scan:.2f}x slower** on the ordered full scan "
                       f"(throughput ratio {ratio_scan:.2f}x)")

    lines = []
    lines.append("# cleveldb benchmark results")
    lines.append("")
    lines.append(f"Measured on {data['machine']} ({platform.system()} {platform.release()}, "
                 f"Python {platform.python_version()}, SQLite {sqlite3.sqlite_version}, "
                 f"C+ 0.4.0-alpha).")
    lines.append(f"Workload: {args.entries:,} keys x {args.value_size}-byte values, "
                 f"{args.gets:,} random point lookups. Date: {data['date']}.")
    lines.append("")
    lines.append("Reproduce with:")
    lines.append("")
    lines.append("```sh")
    lines.append(f"python3 benchmarks/cleveldb/bench.py --entries {args.entries} "
                 f"--value-size {args.value_size} --gets {args.gets} --write")
    lines.append("```")
    lines.append("")
    lines.append("## 1. In-process engine (cleveldb bench)")
    lines.append("")
    lines.append("One process drives the C+ engine API directly (batches of 1,000, `--no-sync`).")
    lines.append("")
    lines.append("| Measurement | Result |")
    lines.append("| --- | --- |")
    lines.append(f"| bulk write ({eng['entries']:,} entries) | {eng['put_ms']:.1f} ms · "
                 f"{eng['put_ops_per_sec']:,.0f} ops/s · {eng['put_mb_per_sec']:.1f} MB/s |")
    lines.append(f"| random get ({eng['gets']:,} lookups) | {eng['get_ms']:.1f} ms · "
                 f"{eng['get_ops_per_sec']:,.0f} ops/s |")
    lines.append(f"| forward scan | {eng['scan_ms']:.1f} ms · "
                 f"{eng['scan_entries_per_sec']:,.0f} entries/s |")
    lines.append(f"| reverse scan | {eng['reverse_scan_ms']:.1f} ms · "
                 f"{eng['reverse_scan_entries_per_sec']:,.0f} entries/s |")
    lines.append(f"| reopen | {eng['reopen_ms']:.1f} ms |")
    lines.append(f"| manual compaction | {eng['compact_ms']:.1f} ms |")
    lines.append(f"| get after compaction | {eng['get_after_compact_ops_per_sec']:,.0f} ops/s |")
    lines.append(f"| WAL bytes written | {eng['wal_bytes']:,} |")
    lines.append(f"| SST bytes before / after compaction | {eng['sst_bytes_before_compact']:,} / "
                 f"{eng['sst_bytes_after_compact']:,} |")
    lines.append(f"| memtable flushes / automatic compactions | {eng['memtable_flushes']} / "
                 f"{eng['auto_compactions']} |")
    lines.append("")
    lines.append("## 2. Bulk load vs SQLite 3 (CLI process boundaries included)")
    lines.append("")
    lines.append("cleveldb: `import --chunk 1000 --no-sync` then `compact` (two CLI runs, WAL + "
                 "LSM flushes + leveled compaction). SQLite: one transaction with `executemany` "
                 "(`journal_mode=OFF`, `synchronous=OFF`) then `VACUUM`.")
    lines.append("")
    lines.append("| Metric | cleveldb | SQLite 3 |")
    lines.append("| --- | --- | --- |")
    lines.append(f"| load time | {c['import_s']:.2f} s (+ compact {c['compact_s']:.2f} s) | "
                 f"{s['insert_s']:.2f} s (+ VACUUM {s['vacuum_s']:.2f} s) |")
    lines.append(f"| total time | {c['total_s']:.2f} s | {s['total_s']:.2f} s |")
    lines.append(f"| throughput | {c['entries_per_s']:,.0f} entries/s · {c['mb_per_s']:.1f} MB/s | "
                 f"{s['entries_per_s']:,.0f} entries/s · {s['mb_per_s']:.1f} MB/s |")
    lines.append(f"| disk footprint | {c['bytes']:,} bytes ({c['bytes'] / max(1, args.entries):.1f} B/key) | "
                 f"{s['bytes']:,} bytes ({s['bytes'] / max(1, args.entries):.1f} B/key) |")
    lines.append("")
    lines.append(f"{load_phrase}.")
    lines.append("")
    lines.append("cleveldb persisted counters after the run: "
                 f"flushes={c['stats']['persisted']['flushes']}, "
                 f"compactions={c['stats']['persisted']['compactions']}, "
                 f"compacted read={c['stats']['persisted']['compact_bytes_read']:,} B, "
                 f"compacted written={c['stats']['persisted']['compact_bytes_written']:,} B, "
                 f"WAL={c['stats']['persisted']['wal_bytes']:,} B, "
                 f"SST={c['stats']['persisted']['sst_bytes']:,} B, "
                 f"files={c['stats']['files']}.")
    lines.append("")
    lines.append("## 3. Random point reads vs SQLite 3")
    lines.append("")
    lines.append("cleveldb: one persistent `session` process (open once, then `get` per line). "
                 "SQLite: one connection, one `SELECT` per key.")
    lines.append("")
    lines.append("| Metric | cleveldb | SQLite 3 |")
    lines.append("| --- | --- | --- |")
    lines.append(f"| {reads['gets']:,} random gets | {reads['cleveldb_s']:.3f} s | "
                 f"{reads['sqlite_s']:.3f} s |")
    lines.append(f"| throughput | {reads['cleveldb_ops']:,.0f} ops/s | "
                 f"{reads['sqlite_ops']:,.0f} ops/s |")
    lines.append(f"| hits | {reads['cleveldb_hits']:,} | {reads['sqlite_hits']:,} |")
    lines.append("")
    lines.append(f"{read_phrase}.")
    lines.append("")
    lines.append("## 4. Ordered full scan vs SQLite 3")
    lines.append("")
    lines.append("cleveldb: `scan --keys-only` (one CLI run). SQLite: `SELECT k ORDER BY k`.")
    lines.append("")
    lines.append("| Metric | cleveldb | SQLite 3 |")
    lines.append("| --- | --- | --- |")
    lines.append(f"| full ordered scan | {scan['cleveldb_s']:.3f} s | {scan['sqlite_s']:.3f} s |")
    lines.append(f"| throughput | {scan['cleveldb_rows_per_s']:,.0f} rows/s | "
                 f"{scan['sqlite_rows_per_s']:,.0f} rows/s |")
    lines.append(f"| rows | {scan['cleveldb_rows']:,} | {scan['sqlite_rows']:,} |")
    lines.append("")
    lines.append(f"{scan_phrase}.")
    lines.append("")
    lines.append("## Notes and honest gaps")
    lines.append("")
    lines.append("- LevelDB is not installed on this machine (no Homebrew formula present, no "
                 "`plyvel`), so the measured baseline is SQLite 3, the other embedded engine "
                 "named in the roadmap. cleveldb's on-disk layout (WAL + labeled SSTables with "
                 "Bloom filters and level metadata) is LevelDB-style, but no LevelDB numbers are "
                 "claimed here.")
    lines.append("- cleveldb has no block compression (LevelDB ships Snappy by default); SSTables "
                 "store prefix-compressed keys, CRC32C checksums and a Bloom filter per table. "
                 "This is the largest remaining space/IO gap versus LevelDB.")
    lines.append("- The cleveldb and SQLite runs are not symlinked I/O tiers: cleveldb is a "
                 "separate process per CLI call with its own fsyncs on manifest updates, and "
                 "SQLite ran with `journal_mode=OFF` for the bulk load. The in-process engine "
                 "numbers in section 1 show the C+ engine without process boundaries.")
    lines.append("- Single writer per process (no file lock between concurrent processes); "
                 "point lookups read one data block per SSTable that passes the Bloom filter "
                 "(no block cache yet).")
    lines.append("")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--entries", type=int, default=100000)
    ap.add_argument("--value-size", type=int, default=100)
    ap.add_argument("--gets", type=int, default=50000)
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    ensure_binary()
    workdir = tempfile.mkdtemp(prefix="cleveldb-bench-")
    try:
        data = {
            "machine": f"{platform.machine()} / {platform.processor() or 'arm64'}",
            "date": time.strftime("%Y-%m-%d"),
        }
        print("running in-process engine benchmark...", file=sys.stderr)
        data["engine"] = bench_engine(args.entries, args.value_size, args.gets, workdir)
        print("running bulk load comparison vs sqlite3...", file=sys.stderr)
        data["bulk"] = bench_bulk_load(args.entries, args.value_size, workdir)
        print("running random point reads vs sqlite3...", file=sys.stderr)
        data["reads"] = bench_point_reads(args.entries, args.gets, workdir,
                                          os.path.join(workdir, "db"))
        print("running ordered scan vs sqlite3...", file=sys.stderr)
        data["scan"] = bench_scan(args.entries, workdir, os.path.join(workdir, "db"))
        md = render_markdown(data, args)
        if args.write:
            RESULTS.write_text(md)
        if args.json:
            clean = dict(data)
            print(json.dumps(clean, indent=2))
        else:
            print(md)
    finally:
        shutil.rmtree(workdir, ignore_errors=True)


if __name__ == "__main__":
    main()
