#!/usr/bin/env python3
"""Reproducible benchmark for cpg against SQLite 3 (Python's sqlite3 module).

Measures, over real TCP + PostgreSQL v3 wire protocol for cpg and in-process
SQLite for the baseline:
  - single-row autocommit INSERT throughput (durable WAL, fsync per commit)
  - transactional / pipelined bulk INSERT throughput
  - primary-key point SELECT latency
  - secondary-index equality lookup
  - full-table aggregate scan
  - concurrent client insert throughput (4 clients)
  - database size on disk

Usage: python3 benchmarks/cpg/bench.py [--rows N]
"""
import argparse
import json
import os
import shutil
import sqlite3
import statistics
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tests", "cpg"))
from harness import CpgServer, ensure_built  # noqa: E402


def timed(label, fn, repeat=1):
    vals = []
    result = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        result = fn()
        vals.append(time.perf_counter() - t0)
    med = statistics.median(vals)
    return result, {"label": label, "median_s": med, "runs": vals}


def bench_cpg(rows):
    out = {}
    srv = CpgServer(wal_sync="on").start()
    try:
        c = srv.connect()
        c.simple("CREATE TABLE bench (id INT PRIMARY KEY, name TEXT, grp INT, payload TEXT)")

        # 1. single-row autocommit inserts (fsync per commit)
        n_single = min(rows, 1000)
        t0 = time.perf_counter()
        for i in range(n_single):
            c.simple("INSERT INTO bench VALUES (%d, 'name-%d', %d, 'payload-%d')" % (i, i, i % 50, i))
        t_single = time.perf_counter() - t0
        out["single_insert_rows"] = n_single
        out["single_insert_s"] = t_single
        out["single_insert_per_s"] = n_single / t_single

        # 2. transactional bulk insert
        remaining = rows - n_single
        t0 = time.perf_counter()
        c.simple("BEGIN")
        batch = []
        for i in range(n_single, n_single + remaining):
            batch.append("(%d, 'name-%d', %d, 'payload-%d')" % (i, i, i % 50, i))
            if len(batch) >= 500:
                c.simple("INSERT INTO bench VALUES " + ",".join(batch))
                batch = []
        if batch:
            c.simple("INSERT INTO bench VALUES " + ",".join(batch))
        c.simple("COMMIT")
        t_bulk = time.perf_counter() - t0
        out["txn_insert_rows"] = remaining
        out["txn_insert_s"] = t_bulk
        out["txn_insert_per_s"] = remaining / t_bulk

        c.simple("CREATE INDEX bench_grp_idx ON bench (grp)")

        # 3. point select by primary key
        n_point = 2000
        t0 = time.perf_counter()
        for i in range(n_point):
            row = c.rows("SELECT name FROM bench WHERE id = %d" % ((i * 97) % rows))
            assert len(row) == 1
        t_point = time.perf_counter() - t0
        out["point_select_n"] = n_point
        out["point_select_s"] = t_point
        out["point_select_us_each"] = t_point / n_point * 1e6

        # 4. secondary index equality lookup
        n_idx = 500
        t0 = time.perf_counter()
        total = 0
        for i in range(n_idx):
            r = c.rows("SELECT count(*) FROM bench WHERE grp = %d" % (i % 50))
            total += int(r[0][0])
        t_idx = time.perf_counter() - t0
        out["index_lookup_n"] = n_idx
        out["index_lookup_s"] = t_idx
        out["index_lookup_us_each"] = t_idx / n_idx * 1e6

        # 5. full scan aggregate
        t0 = time.perf_counter()
        r = c.rows("SELECT count(*), sum(id), avg(id) FROM bench")
        t_agg = time.perf_counter() - t0
        assert int(r[0][0]) == rows
        out["full_aggregate_s"] = t_agg
        out["full_aggregate_rows"] = rows

        # 6. concurrent clients (4 x 250 autocommit inserts into fresh table)
        c.simple("CREATE TABLE conc (id INT PRIMARY KEY, v TEXT)")

        def worker(w):
            conn = srv.connect()
            for i in range(250):
                conn.simple("INSERT INTO conc VALUES (%d, 'w%d')" % (w * 1000 + i, w))
            conn.close()

        threads = [threading.Thread(target=worker, args=(w,)) for w in range(4)]
        t0 = time.perf_counter()
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        t_conc = time.perf_counter() - t0
        out["concurrent_clients"] = 4
        out["concurrent_inserts"] = 1000
        out["concurrent_s"] = t_conc
        out["concurrent_insert_per_s"] = 1000 / t_conc

        # sizes
        c.simple("CHECKPOINT")
        c.close()
        out["data_dir_bytes"] = sum(
            os.path.getsize(os.path.join(srv.data_dir, f))
            for f in os.listdir(srv.data_dir) if f.startswith("cpg."))
    finally:
        srv.cleanup()

    # sqlite baseline for the same logical work
    sql = {}
    d = tempfile.mkdtemp(prefix="cpg-bench-sqlite-")
    try:
        db = sqlite3.connect(os.path.join(d, "bench.sqlite"))
        db.execute("PRAGMA journal_mode=WAL")
        db.execute("PRAGMA synchronous=FULL")
        db.execute("CREATE TABLE bench (id INTEGER PRIMARY KEY, name TEXT, grp INTEGER, payload TEXT)")
        n_single = min(rows, 1000)
        t0 = time.perf_counter()
        for i in range(n_single):
            db.execute("INSERT INTO bench VALUES (?, ?, ?, ?)", (i, "name-%d" % i, i % 50, "payload-%d" % i))
            db.commit()
        t_single = time.perf_counter() - t0
        sql["single_insert_rows"] = n_single
        sql["single_insert_s"] = t_single
        sql["single_insert_per_s"] = n_single / t_single

        remaining = rows - n_single
        t0 = time.perf_counter()
        db.execute("BEGIN")
        db.executemany("INSERT INTO bench VALUES (?, ?, ?, ?)",
                       [(i, "name-%d" % i, i % 50, "payload-%d" % i) for i in range(n_single, rows)])
        db.commit()
        t_bulk = time.perf_counter() - t0
        sql["txn_insert_rows"] = remaining
        sql["txn_insert_s"] = t_bulk
        sql["txn_insert_per_s"] = remaining / t_bulk

        db.execute("CREATE INDEX bench_grp_idx ON bench (grp)")
        db.commit()

        n_point = 2000
        t0 = time.perf_counter()
        for i in range(n_point):
            row = db.execute("SELECT name FROM bench WHERE id = ?", ((i * 97) % rows,)).fetchone()
            assert row is not None
        t_point = time.perf_counter() - t0
        sql["point_select_n"] = n_point
        sql["point_select_s"] = t_point
        sql["point_select_us_each"] = t_point / n_point * 1e6

        n_idx = 500
        t0 = time.perf_counter()
        for i in range(n_idx):
            db.execute("SELECT count(*) FROM bench WHERE grp = ?", (i % 50,)).fetchone()
        t_idx = time.perf_counter() - t0
        sql["index_lookup_n"] = n_idx
        sql["index_lookup_s"] = t_idx
        sql["index_lookup_us_each"] = t_idx / n_idx * 1e6

        t0 = time.perf_counter()
        r = db.execute("SELECT count(*), sum(id), avg(id) FROM bench").fetchone()
        sql["full_aggregate_s"] = time.perf_counter() - t0
        assert r[0] == rows

        db.execute("CREATE TABLE conc (id INTEGER PRIMARY KEY, v TEXT)")
        t0 = time.perf_counter()
        db.execute("BEGIN")
        for w in range(4):
            for i in range(250):
                db.execute("INSERT INTO conc VALUES (?, ?)", (w * 1000 + i, "w%d" % w))
        db.commit()
        t0s = time.perf_counter() - t0
        sql["concurrent_s"] = t0s
        sql["concurrent_insert_per_s"] = 1000 / t0s
        db.close()
        sql["db_bytes"] = os.path.getsize(os.path.join(d, "bench.sqlite"))
    finally:
        shutil.rmtree(d, ignore_errors=True)
    return out, sql


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rows", type=int, default=5000)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    ensure_built()
    print("cpg benchmark: %d rows, durable WAL (fsync per commit)" % args.rows)
    cpg, sql = bench_cpg(args.rows)

    def r_throughput(): pass

    def slower_ratio(cpg_metric, sql_metric):
        """Return how many times slower cpg is (throughput: cpg/sql; latency: cpg/sql)."""
        if cpg_metric == 0:
            return 0.0
        return sql_metric / cpg_metric

    rows = [
        ("Single-row autocommit INSERT (fsync per commit)",
         "%.0f rows/s (%.2f ms/row)" % (cpg["single_insert_per_s"], cpg["single_insert_s"] / cpg["single_insert_rows"] * 1000),
         "%.0f rows/s (%.2f ms/row)" % (sql["single_insert_per_s"], sql["single_insert_s"] / sql["single_insert_rows"] * 1000),
         sql["single_insert_per_s"] / cpg["single_insert_per_s"]),
        ("Transactional bulk INSERT",
         "%.0f rows/s" % cpg["txn_insert_per_s"], "%.0f rows/s" % sql["txn_insert_per_s"],
         sql["txn_insert_per_s"] / cpg["txn_insert_per_s"]),
        ("Primary-key point SELECT",
         "%.1f us/query" % cpg["point_select_us_each"], "%.1f us/query" % sql["point_select_us_each"],
         cpg["point_select_us_each"] / sql["point_select_us_each"]),
        ("Secondary index equality count",
         "%.1f us/query" % cpg["index_lookup_us_each"], "%.1f us/query" % sql["index_lookup_us_each"],
         cpg["index_lookup_us_each"] / sql["index_lookup_us_each"]),
        ("Full scan aggregate (count/sum/avg)",
         "%.1f ms" % (cpg["full_aggregate_s"] * 1000), "%.1f ms" % (sql["full_aggregate_s"] * 1000),
         cpg["full_aggregate_s"] / sql["full_aggregate_s"]),
        ("Concurrent INSERT (4 clients vs 1 SQLite txn)",
         "%.0f rows/s" % cpg["concurrent_insert_per_s"], "%.0f rows/s" % sql["concurrent_insert_per_s"],
         sql["concurrent_insert_per_s"] / cpg["concurrent_insert_per_s"]),
    ]
    print()
    print("| Benchmark | cpg | SQLite 3 | cpg vs SQLite |")
    print("| --- | --- | --- | --- |")
    for name, a, b, r in rows:
        label = "%.0fx slower" % r if r >= 1 else "%.2fx faster" % (1.0 / r if r else 0)
        print("| %s | %s | %s | %s |" % (name, a, b, label))
    print()
    print("Data size: cpg %.1f KiB vs SQLite %.1f KiB" % (cpg["data_dir_bytes"] / 1024, sql["db_bytes"] / 1024))
    if args.json:
        with open(args.json, "w") as f:
            json.dump({"cpg": cpg, "sqlite": sql, "rows": args.rows}, f, indent=2)


if __name__ == "__main__":
    main()
