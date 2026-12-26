#!/usr/bin/env python3
"""Benchmarks for cdbstudio (apps/cdbstudio).

Measures end-to-end wall-clock time of the release binary against baselines
that ship with macOS: the `sqlite3` CLI and the Python `sqlite3` / `csv` /
`json` modules. Everything runs locally on generated data, no network.

Usage: python3 benchmarks/cdbstudio/bench.py [--rows N] [--json out.json]
"""
import argparse
import csv
import json
import os
import random
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "apps" / "cdbstudio" / "bin" / "cdbstudio"
SQLITE3 = shutil.which("sqlite3")
PY = sys.executable


def gen_csv(path: Path, rows: int) -> None:
    rnd = random.Random(42)
    statuses = ["paid", "pending", "shipped", "refunded", "cancelled"]
    with path.open("w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["id", "name", "email", "status", "qty", "price"])
        for i in range(rows):
            w.writerow([i + 1, f"Customer {i}", f"user{i}@example.com",
                        statuses[i % len(statuses)], rnd.randint(1, 20),
                        f"{rnd.uniform(1, 500):.2f}"])


def time_cmd(cmd, repeat=5, env=None):
    times = []
    out = None
    for _ in range(repeat):
        t0 = time.perf_counter()
        r = subprocess.run(cmd, capture_output=True, text=True, env=env)
        times.append((time.perf_counter() - t0) * 1000.0)
        if r.returncode != 0:
            raise RuntimeError(f"command failed ({r.returncode}): {' '.join(map(str, cmd))}\n{r.stderr}")
        out = r.stdout
    return {"median_ms": statistics.median(times), "min_ms": min(times), "max_ms": max(times)}, out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rows", type=int, default=50000)
    ap.add_argument("--repeat", type=int, default=5)
    ap.add_argument("--json", dest="json_out", default=None)
    args = ap.parse_args()

    if not BIN.exists():
        sys.exit(f"missing binary {BIN}; run apps/cdbstudio/build.sh first")

    tmp = Path(tempfile.mkdtemp(prefix="cdbstudio-bench-"))
    env = dict(os.environ)
    env["CDBSTUDIO_HISTORY"] = str(tmp / "history.tsv")
    csv_path = tmp / "big.csv"
    db_path = tmp / "big.db"
    results = []

    def record(name, ours, base_name=None, base=None, note=""):
        row = {"benchmark": name, "cdbstudio_ms": round(ours["median_ms"], 2)}
        if base is not None:
            row["baseline"] = base_name
            row["baseline_ms"] = round(base["median_ms"], 2)
            row["ratio"] = round(ours["median_ms"] / base["median_ms"], 2)
        row["note"] = note
        results.append(row)
        comp = ""
        if base is not None:
            comp = f"  vs {base_name}: {base['median_ms']:.2f} ms (x{ours['median_ms']/base['median_ms']:.2f})"
        print(f"{name:44s} {ours['median_ms']:8.2f} ms{comp}")

    print(f"cdbstudio benchmark: {args.rows:,} rows, median of {args.repeat} runs")
    gen_csv(csv_path, args.rows)
    csv_mb = csv_path.stat().st_size / 1e6
    print(f"generated CSV: {csv_path.stat().st_size:,} bytes ({csv_mb:.2f} MB)")

    # 1. CSV -> SQLite import
    subprocess.run([str(BIN), "--db", db_path, "--create", "-q", "CREATE TABLE seed(x)"], env=env,
                   check=True, capture_output=True)
    ours, _ = time_cmd([str(BIN), "--db", db_path, "--import-csv", str(csv_path), "--table", "big"],
                       repeat=1, env=env)
    py_import = f"""
import sqlite3, csv, time
t0=time.perf_counter()
db=sqlite3.connect({str(db_path)!r})
db.execute("DROP TABLE IF EXISTS big")
db.execute("CREATE TABLE big(id INTEGER, name TEXT, email TEXT, status TEXT, qty INTEGER, price REAL)")
with open({str(csv_path)!r}) as f:
    r=csv.reader(f); next(r)
    db.executemany("INSERT INTO big VALUES (?,?,?,?,?,?)", ((int(a),b,c,d,int(e),float(g)) for a,b,c,d,e,g in r))
db.commit()
print((time.perf_counter()-t0)*1000)
"""
    t0 = time.perf_counter()
    r = subprocess.run([PY, "-c", py_import], capture_output=True, text=True, check=True)
    py_ms = float(r.stdout.strip())
    record(f"CSV import ({args.rows:,} rows into SQLite)", ours,
           "python sqlite3 executemany", {"median_ms": py_ms},
           "import builds a table from the CSV file and inserts inside one transaction")

    # make sure the python run left the same table shape for later queries
    # 2. cold start: list tables
    ours, _ = time_cmd([str(BIN), "--db", str(db_path), "--tables", "--no-history"], args.repeat, env)
    base, _ = time_cmd([SQLITE3, str(db_path), ".tables"], args.repeat)
    record("catalogue: list tables (cold start)", ours, "sqlite3 CLI .tables", base)

    # 3. full scan aggregate
    q = "SELECT status, COUNT(*) AS orders, ROUND(SUM(price*qty),2) AS revenue FROM big GROUP BY status ORDER BY revenue DESC"
    ours, out1 = time_cmd([str(BIN), "--db", str(db_path), "-q", q, "--no-history"], args.repeat, env)
    base, out2 = time_cmd([SQLITE3, str(db_path), q], args.repeat)
    assert "refunded" in out1 and "pending" in out2
    record(f"aggregate: GROUP BY over {args.rows:,} rows", ours, "sqlite3 CLI", base)

    # 4. filtered result set, machine-readable output
    q = "SELECT id, name, qty, price FROM big WHERE price > 400 AND status = 'paid' ORDER BY price DESC LIMIT 500"
    ours, out1 = time_cmd([str(BIN), "--db", str(db_path), "-q", q, "-f", "json", "--no-history"], args.repeat, env)
    py_q = f"""
import sqlite3, json, time
t0=time.perf_counter()
db=sqlite3.connect({str(db_path)!r})
cur=db.execute({q!r})
cols=[d[0] for d in cur.description]
print(json.dumps([dict(zip(cols,row)) for row in cur.fetchall()]))
"""
    base, _ = time_cmd([PY, "-c", py_q], args.repeat)
    rows = json.loads(out1)
    assert len(rows) > 0 and "price" in rows[0]
    record("query + JSON output (<=500 rows)", ours, "python sqlite3 + json", base)

    # 5. export 50k rows to JSON file
    jout = tmp / "out.json"
    ours, _ = time_cmd([str(BIN), "--db", str(db_path), "--export", "json", "--table", "big", "--out", str(jout)],
                       args.repeat, env)
    py_export = f"""
import sqlite3, json, time
t0=time.perf_counter()
db=sqlite3.connect({str(db_path)!r})
cur=db.execute("SELECT * FROM big")
cols=[d[0] for d in cur.description]
rows=[dict(zip(cols,row)) for row in cur.fetchall()]
open({str(tmp/'py.json')!r},"w").write(json.dumps(rows))
print((time.perf_counter()-t0)*1000)
"""
    r = subprocess.run([PY, "-c", py_export], capture_output=True, text=True, check=True)
    record(f"export {args.rows:,} rows to JSON file", ours, "python sqlite3 + json",
           {"median_ms": float(r.stdout.strip())})
    assert jout.stat().st_size > 1_000_000

    # 6. CSV file opened as a table (in-memory import + query)
    ours, out = time_cmd([str(BIN), "--db", str(csv_path), "-q", "SELECT COUNT(*) AS n FROM big",
                          "-f", "json", "--no-history"], args.repeat, env)
    assert json.loads(out)[0]["n"] == args.rows
    py_csv = f"""
import csv, time
t0=time.perf_counter()
with open({str(csv_path)!r}) as f:
    r=csv.reader(f); next(r); n=sum(1 for _ in r)
print(n)
"""
    base, _ = time_cmd([PY, "-c", py_csv], args.repeat)
    record("CSV counted through SQL (in-memory import)", ours, "python csv.reader count", base)

    # 7. CSV write-back after an update
    cpath2 = tmp / "editable.csv"
    shutil.copyfile(csv_path, cpath2)
    ours, _ = time_cmd([str(BIN), "--db", str(cpath2), "-q",
                        "UPDATE editable SET status = 'archived' WHERE id <= 100", "--no-history", "--save-csv"],
                       args.repeat, env)
    py_write = f"""
import csv, time
t0=time.perf_counter()
with open({str(csv_path)!r}) as f:
    rows=list(csv.reader(f))
with open({str(tmp/'py-edited.csv')!r},"w",newline="") as f:
    csv.writer(f).writerows(rows)
print((time.perf_counter()-t0)*1000)
"""
    r = subprocess.run([PY, "-c", py_write], capture_output=True, text=True, check=True)
    record("CSV update + atomic write-back", ours, "python csv read+rewrite",
           {"median_ms": float(r.stdout.strip())})

    # 8. headless GUI frame render
    bmp = tmp / "frame.bmp"
    ours, _ = time_cmd([str(BIN), "--db", str(db_path), "--tab", "data", "--render", str(bmp)], 3, env)
    record("headless GUI frame render (1536x1020 BMP)", ours, note="cold process, includes SDL surface + drawing")
    assert bmp.exists()

    # 9. engine selftest
    ours, _ = time_cmd([str(BIN), "--selftest"], args.repeat, env)
    record("engine selftest (16 checks)", ours, note="16 in-process engine checks")

    if args.json_out:
        Path(args.json_out).write_text(json.dumps(results, indent=2))
    print("\nJSON summary written to", args.json_out) if args.json_out else None
    shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
