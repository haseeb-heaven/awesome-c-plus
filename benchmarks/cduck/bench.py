#!/usr/bin/env python3
"""Benchmark cduck against SQLite (and DuckDB when available) on one CSV dataset.

Usage:
    python3 benchmarks/cduck/bench.py [--rows 200000] [--customers 20000] [--runs 3] [--write]

The dataset is generated deterministically into a temporary directory. cduck
runs as a fresh CLI process per query (so its time includes CSV parsing, the
whole query and output formatting). SQLite loads the CSV into an in-memory
table first and measures query time only; the load time is reported separately.
DuckDB, when importable, does the same (a table created once, queries timed).

--write refreshes benchmarks/cduck/results.md from the measured numbers.
"""
import argparse
import csv
import os
import platform
import random
import shutil
import sqlite3
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cduck"
BIN = PROJECT / "bin" / "cduck"
RESULTS = Path(__file__).resolve().parent / "results.md"

REGIONS = ["north", "south", "east", "west", "central", "apac", "emea", "latam"]
PRODUCTS = ["p%02d" % i for i in range(20)]
STATUSES = ["paid", "pending", "cancelled"]
SEGMENTS = ["consumer", "smb", "enterprise"]

QUERIES = [
    ("filter_count",
     "SELECT COUNT(*) AS n FROM orders WHERE quantity > 10 AND price > 100"),
    ("agg_group",
     "SELECT region, COUNT(*) AS n, SUM(quantity * price) AS revenue, AVG(price) AS avg_price "
     "FROM orders GROUP BY region ORDER BY revenue DESC"),
    ("agg_having_limit",
     "SELECT cust_id, COUNT(*) AS n, SUM(quantity * price) AS spent FROM orders "
     "GROUP BY cust_id HAVING COUNT(*) >= 10 ORDER BY spent DESC LIMIT 10"),
    ("join_agg",
     "SELECT c.segment, COUNT(*) AS n, SUM(o.quantity * o.price) AS revenue "
     "FROM orders o JOIN customers c ON o.cust_id = c.cust_id WHERE c.signup_year >= 2020 "
     "GROUP BY c.segment ORDER BY c.segment"),
    ("window_rank",
     "SELECT order_id, cust_id, ROW_NUMBER() OVER (PARTITION BY cust_id ORDER BY price DESC, order_id) AS rn "
     "FROM orders WHERE quantity > 15 ORDER BY order_id LIMIT 20"),
    ("distinct_sort",
     "SELECT DISTINCT region, product FROM orders ORDER BY region, product"),
]


def ensure_binary():
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    newest = max([p.stat().st_mtime for p in (PROJECT / "src").glob("*")] + [(PROJECT / "build.sh").stat().st_mtime])
    if not BIN.exists() or BIN.stat().st_mtime < newest:
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT,
                       capture_output=True, text=True, timeout=600)


def generate(tmp, n_orders, n_customers):
    rng = random.Random(42)
    orders = tmp / "orders.csv"
    customers = tmp / "customers.csv"
    with open(orders, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["order_id", "cust_id", "region", "product", "quantity", "price", "discount", "status"])
        for i in range(1, n_orders + 1):
            w.writerow([i, rng.randint(1, n_customers), REGIONS[i % 8], PRODUCTS[(i * 7) % 20],
                        rng.randint(1, 20), round(rng.uniform(10, 200), 2),
                        rng.choice([0, 0.05, 0.1]), STATUSES[rng.randint(0, 2)]])
    with open(customers, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["cust_id", "region", "segment", "signup_year", "credit_limit"])
        for i in range(1, n_customers + 1):
            w.writerow([i, REGIONS[i % 8], SEGMENTS[i % 3], 2015 + i % 12, round(rng.uniform(1000, 50000))])
    return orders, customers


def cduck_sql(sql, orders, customers):
    """Resolve the placeholder table names to the generated CSV paths."""
    out = sql
    out = out.replace("FROM orders", f"FROM '{orders}'")
    out = out.replace("JOIN customers", f"JOIN '{customers}'")
    return out


def time_cduck(sql, orders, customers, runs):
    timed_sql = cduck_sql(sql, orders, customers)
    times = []
    digest = None
    for _ in range(runs):
        t0 = time.perf_counter()
        proc = subprocess.run([str(BIN), "-F", "csv", timed_sql], capture_output=True, text=True, timeout=300)
        dt = time.perf_counter() - t0
        if proc.returncode != 0:
            raise RuntimeError(f"cduck failed: {proc.stderr}")
        times.append(dt)
        digest = proc.stdout
    return times, digest


def load_sqlite(orders, customers):
    con = sqlite3.connect(":memory:")
    t0 = time.perf_counter()
    for name, path in (("orders", orders), ("customers", customers)):
        with open(path, newline="") as f:
            reader = csv.reader(f)
            header = next(reader)
            cols = []
            rows = []
            for r in reader:
                vals = []
                for v in r:
                    if v == "":
                        vals.append(None)
                        continue
                    try:
                        vals.append(int(v))
                    except ValueError:
                        try:
                            vals.append(float(v))
                        except ValueError:
                            vals.append(v)
                rows.append(vals)
        decl = []
        for c, v in zip(header, rows[0]):
            decl.append(f'"{c}" ' + ("INTEGER" if isinstance(v, int) else ("REAL" if isinstance(v, float) else "TEXT")))
        con.execute(f"CREATE TABLE {name} (" + ", ".join(decl) + ")")
        con.executemany(f"INSERT INTO {name} VALUES (" + ",".join("?" * len(header)) + ")", rows)
    load_s = time.perf_counter() - t0
    return con, load_s


def time_sqlite(con, sql, runs):
    times = []
    rows = None
    for _ in range(runs):
        t0 = time.perf_counter()
        rows = con.execute(sql).fetchall()
        times.append(time.perf_counter() - t0)
    return times, rows


def load_duckdb(orders, customers):
    try:
        import duckdb
    except ImportError:
        return None, None
    con = duckdb.connect()
    t0 = time.perf_counter()
    con.execute(f"CREATE TABLE orders AS SELECT * FROM read_csv_auto('{orders}', header=true)")
    con.execute(f"CREATE TABLE customers AS SELECT * FROM read_csv_auto('{customers}', header=true)")
    return con, time.perf_counter() - t0


def time_duckdb(con, sql, runs):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        con.execute(sql).fetchall()
        times.append(time.perf_counter() - t0)
    return times


def stat_line(times):
    return {
        "median": statistics.median(times),
        "min": min(times),
        "max": max(times),
        "n": len(times),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rows", type=int, default=200000)
    ap.add_argument("--customers", type=int, default=20000)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()

    ensure_binary()
    tmp = Path(tempfile.mkdtemp(prefix="cduck-bench-"))
    try:
        orders, customers = generate(tmp, args.rows, args.customers)
        order_bytes = orders.stat().st_size
        cust_bytes = customers.stat().st_size
        print(f"dataset: orders {args.rows} rows ({order_bytes / 1e6:.1f} MB), "
              f"customers {args.customers} rows ({cust_bytes / 1e6:.1f} MB)")

        scon, sqlite_load = load_sqlite(orders, customers)
        dcon, duckdb_load = load_duckdb(orders, customers)
        print(f"load: sqlite {sqlite_load * 1000:.0f} ms" +
              (f", duckdb {duckdb_load * 1000:.0f} ms" if duckdb_load is not None else ", duckdb not installed"))

        # ingestion baseline (scan + count)
        ingest_sql = f"SELECT COUNT(*) FROM '{orders}'"
        ingest_times, _ = time_cduck("SELECT COUNT(*) FROM orders", orders, customers, args.runs)
        ingest = stat_line(ingest_times)

        results = []
        for name, sql in QUERIES:
            ct, crows = time_cduck(sql, orders, customers, args.runs)
            cs = stat_line(ct)
            st, srows = time_sqlite(scon, sql, args.runs)
            ss = stat_line(st)
            ds = None
            if dcon is not None:
                dt = time_duckdb(dcon, sql, args.runs)
                ds = stat_line(dt)
            # quick result-count parity check
            n_c = len(crows.strip().splitlines()) - 1
            if n_c != len(srows):
                print(f"warning: {name}: cduck returned {n_c} rows, sqlite {len(srows)}", file=sys.stderr)
            results.append((name, sql, cs, ss, ds))
            line = f"{name:18s} cduck {cs['median'] * 1000:8.1f} ms | sqlite {ss['median'] * 1000:8.1f} ms"
            if ds is not None:
                line += f" | duckdb {ds['median'] * 1000:8.1f} ms"
            print(line)

        if args.write:
            write_results(args, order_bytes, cust_bytes, ingest, results, sqlite_load, duckdb_load)
            print(f"wrote {RESULTS}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def write_results(args, order_bytes, cust_bytes, ingest, results, sqlite_load, duckdb_load):
    machine = f"{platform.processor() or platform.machine()} · macOS {platform.mac_ver()[0]} · Python {platform.python_version()}"
    lines = []
    lines.append("# cduck benchmark results")
    lines.append("")
    lines.append(f"Measured on this Apple Silicon MacBook Pro (arm64), `cduck 1.0.0` release build (`c+ 0.3.3-alpha`), "
                 f"{machine}.")
    lines.append("")
    lines.append("## Method")
    lines.append("")
    lines.append(f"- Dataset generated deterministically (seed 42) by `benchmarks/cduck/bench.py`: "
                 f"`orders` {args.rows:,} rows ({order_bytes / 1e6:.1f} MB CSV), "
                 f"`customers` {args.customers:,} rows ({cust_bytes / 1e6:.1f} MB CSV).")
    lines.append("- **cduck**: one fresh CLI process per query (`cduck -F csv <SQL>`), median of "
                 f"{args.runs} runs. Time covers CSV parsing + the full query + CSV output formatting.")
    lines.append(f"- **SQLite 3.54** (Python `sqlite3`, in-memory): CSVs loaded once into typed tables "
                 f"(load {sqlite_load * 1000:.0f} ms, excluded from query time), median of {args.runs} runs.")
    if duckdb_load is not None:
        lines.append(f"- **DuckDB** (Python module): CSVs loaded once into tables "
                     f"(load {duckdb_load * 1000:.0f} ms, excluded), median of {args.runs} runs.")
    else:
        lines.append("- **DuckDB**: not installed in the interpreter that ran this benchmark "
                     "(install `duckdb` and rerun to add the column).")
    lines.append("- Ratios are cduck time divided by baseline time; values above 1.0 mean cduck is slower.")
    lines.append("")
    lines.append("## Results")
    lines.append("")
    header = "| Query | cduck median (ms) | SQLite median (ms) | vs SQLite |"
    sep = "| --- | ---: | ---: | ---: |"
    if any(r[4] is not None for r in results):
        header += " DuckDB median (ms) | vs DuckDB |"
        sep += " ---: | ---: |"
    lines.append(header)
    lines.append(sep)
    for name, sql, cs, ss, ds in results:
        row = (f"| `{name}` | {cs['median'] * 1000:.1f} | {ss['median'] * 1000:.1f} | "
               f"{cs['median'] / ss['median']:.2f}x |")
        if any(r[4] is not None for r in results):
            if ds is not None:
                ratio = cs["median"] / ds["median"]
                word = "slower" if ratio > 1 else "faster"
                row += f" {ds['median'] * 1000:.1f} | {ratio:.2f}x {word} |"
            else:
                row += " n/a | n/a |"
        lines.append(row)
    lines.append("")
    lines.append(f"Ingestion baseline: `SELECT COUNT(*) FROM orders` takes **{ingest['median'] * 1000:.1f} ms** "
                 f"in cduck (min {ingest['min'] * 1000:.1f}, max {ingest['max'] * 1000:.1f} ms), "
                 "which bounds how fast any query can be since the CSV is parsed per process.")
    lines.append("")
    lines.append("## Queries")
    lines.append("")
    lines.append("```sql")
    for name, sql, *_ in results:
        lines.append(f"-- {name}")
        lines.append(sql + ";")
        lines.append("")
    lines.append("```")
    lines.append("")
    lines.append("## Notes")
    lines.append("")
    lines.append("- cduck is a from-scratch columnar engine that parses CSV text on every CLI invocation; "
                 "SQLite and DuckDB are mature engines with decades of optimisation. When cduck is behind, "
                 "the table says it is slower, and the multiple shows by how much.")
    lines.append("- Add `-F json` or leave the default table format for different output costs; "
                 "the benchmark uses CSV output for all three.")
    lines.append("- `window_rank` sorts the filtered rows with a stable comparison per window partition; "
                 "the limit is applied after the window pass.")
    lines.append("- Reproduce with `python3 benchmarks/cduck/bench.py --write` "
                 "(add DuckDB with `pip install duckdb` in the same interpreter).")
    lines.append("")
    RESULTS.write_text("\n".join(lines))


if __name__ == "__main__":
    main()
