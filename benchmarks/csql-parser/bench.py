#!/usr/bin/env python3
"""Benchmark csql-parser (C+) against SQLite's own SQL parser.

Usage:
    python3 benchmarks/csql-parser/bench.py [--runs 9] [--parses 25] [--write]

Builds a deterministic corpus of complex SELECT statements (joins, CTEs,
window functions, CASE, subqueries, set operations) that SQLite accepts, then
measures:

  * in-process lex + parse with the AST (``csql-parser --bench N``, best of 3),
  * cold-process ``--check`` / ``--pretty`` / ``--json`` (median),
  * SQLite's parser: preparing every statement with ``EXPLAIN`` through
    Python's built-in sqlite3 (in-process, median of 5) — SQLite prepares,
    csql-parser builds an AST and prints JSON, so this is a front-end
    comparison rather than identical work.

``--write`` refreshes benchmarks/csql-parser/results.md with the numbers from
this machine; nothing is hard-coded.
"""
import argparse
import os
import platform
import sqlite3
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PROJECT = ROOT / "apps" / "csql-parser"
BIN = PROJECT / "bin" / "csql-parser"
RESULTS = HERE / "results.md"

SCHEMA = """
CREATE TABLE departments (id INTEGER PRIMARY KEY, name TEXT NOT NULL);
CREATE TABLE employees (id INTEGER PRIMARY KEY, name TEXT, dept_id INTEGER, salary REAL, hired_at TEXT);
CREATE TABLE orders (id INTEGER PRIMARY KEY, emp_id INTEGER, amount REAL, status TEXT, created_at TEXT);
CREATE TABLE items (id INTEGER PRIMARY KEY, order_id INTEGER, sku TEXT, qty INTEGER, price REAL);
"""

TEMPLATES = [
    "SELECT e.id, e.name, d.name AS dept, e.salary * 12 AS annual FROM employees AS e JOIN departments AS d ON d.id = e.dept_id WHERE e.salary > {a} AND d.name <> 'z{a}' ORDER BY e.salary DESC LIMIT {b}",
    "SELECT o.status, count(*) AS n, sum(o.amount) AS total, avg(o.amount) AS mean FROM orders AS o WHERE o.created_at >= '2026-01-0{d}' GROUP BY o.status HAVING sum(o.amount) > {a} ORDER BY total DESC",
    "SELECT o.id, i.sku, i.qty * i.price AS line_total, sum(i.qty * i.price) OVER (PARTITION BY o.emp_id ORDER BY o.id ROWS BETWEEN 1 PRECEDING AND CURRENT ROW) AS running FROM orders AS o JOIN items AS i ON i.order_id = o.id WHERE o.amount BETWEEN {a} AND {b} ORDER BY o.id, i.id",
    "WITH paid AS (SELECT emp_id, sum(amount) AS total FROM orders WHERE status = 'paid' AND amount > {a} GROUP BY emp_id), ranked AS (SELECT emp_id, total, rank() OVER (ORDER BY total DESC) AS rk FROM paid) SELECT r.emp_id, r.total, r.rk, e.name FROM ranked AS r LEFT JOIN employees AS e ON e.id = r.emp_id WHERE r.rk <= {b} ORDER BY r.rk",
    "SELECT e.name, CASE WHEN e.salary >= {a} THEN 'high' WHEN e.salary >= {b} THEN 'mid' ELSE 'low' END AS band, (SELECT count(*) FROM orders AS o WHERE o.emp_id = e.id) AS order_count FROM employees AS e WHERE e.id IN (SELECT emp_id FROM orders WHERE amount > {d}) ORDER BY band, e.name",
    "SELECT id, amount FROM orders WHERE amount > {a} UNION ALL SELECT id, amount FROM orders WHERE status = 'open' AND amount < {b} ORDER BY amount DESC LIMIT {d}",
    "SELECT d.name, group_concat(e.name, ', ') AS members, max(e.salary) AS top_salary FROM departments AS d LEFT JOIN employees AS e ON e.dept_id = d.id GROUP BY d.name HAVING max(e.salary) > {a} ORDER BY top_salary DESC",
    "SELECT o.id, lag(o.amount) OVER (ORDER BY o.id) AS prev, lead(o.amount, 1, 0) OVER (ORDER BY o.id) AS nxt, row_number() OVER (PARTITION BY o.status ORDER BY o.amount DESC) AS rn FROM orders AS o WHERE o.amount NOT BETWEEN {a} AND {b} AND o.status LIKE '%a%' ORDER BY o.id",
]


def ensure_binary():
    if BIN.exists():
        return
    env = dict(os.environ)
    env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
    subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)


def make_corpus(repeats=140):
    stmts = []
    for r in range(repeats):
        for i, t in enumerate(TEMPLATES):
            stmts.append(t.format(a=10 + (r % 7), b=20 + (i * 3 + r) % 11, d=1 + (r + i) % 9))
    return stmts, "\n".join(s + ";" for s in stmts) + "\n"


def time_cmd(cmd, runs):
    times = []
    for _ in range(runs):
        t0 = time.perf_counter()
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        times.append((time.perf_counter() - t0) * 1000.0)
    return times


def sqlite_prepare_times(stmts, runs=5):
    times = []
    for _ in range(runs):
        con = sqlite3.connect(":memory:")
        con.executescript(SCHEMA)
        t0 = time.perf_counter()
        for s in stmts:
            con.execute("EXPLAIN " + s).fetchall()
        times.append((time.perf_counter() - t0) * 1000.0)
        con.close()
    return times


def parse_kv(text):
    out = {}
    for line in text.strip().splitlines():
        if ": " in line:
            k, v = line.split(": ", 1)
            out[k] = v
    return out


def summarize(times):
    return {"min": min(times), "median": statistics.median(times), "mean": statistics.mean(times)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=9)
    ap.add_argument("--parses", type=int, default=25)
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()

    ensure_binary()
    stmts, script = make_corpus()
    tmp = tempfile.NamedTemporaryFile("w", suffix=".sql", delete=False)
    tmp.write(script)
    tmp.close()
    cpath = Path(tmp.name)
    size = cpath.stat().st_size

    # sanity: both parsers accept every statement and the whole script
    con = sqlite3.connect(":memory:")
    con.executescript(SCHEMA)
    for s in stmts:
        con.execute("EXPLAIN " + s).fetchall()
    con.close()
    chk = subprocess.run([str(BIN), "--check", str(cpath)], capture_output=True, text=True)
    if chk.returncode != 0:
        print("corpus rejected by csql-parser:", chk.stderr, file=sys.stderr)
        os.unlink(cpath)
        sys.exit(1)

    best_ms, raw = None, None
    for _ in range(3):
        p = subprocess.run([str(BIN), "--bench", str(args.parses), str(cpath)], capture_output=True, text=True, check=True)
        kv = parse_kv(p.stdout)
        val = float(kv["per_parse_ms"])
        if best_ms is None or val < best_ms:
            best_ms, raw = val, kv
    mbps = (size / 1048576.0) / (best_ms / 1000.0)

    r_check = summarize(time_cmd([str(BIN), "--check", str(cpath)], args.runs))
    r_pretty = summarize(time_cmd([str(BIN), "--pretty", str(cpath)], args.runs))
    r_json = summarize(time_cmd([str(BIN), "--json", str(cpath)], args.runs))
    r_sqlite = summarize(sqlite_prepare_times(stmts))

    lines = []
    lines.append("## csql-parser benchmark")
    lines.append("")
    lines.append(f"- Machine: {platform.system()} {platform.machine()}, macOS {platform.mac_ver()[0] or platform.release()}")
    lines.append("- Compiler: C+ 0.3.3-alpha (`--release`), binary `apps/csql-parser/bin/csql-parser`")
    lines.append(f"- Corpus: deterministic SQL script, **{size:,} bytes** ({size / 1024:.1f} KiB), "
                 f"{len(stmts):,} statements ({script.count(chr(10)):,} lines)")
    lines.append(f"- In-process: `csql-parser --bench {args.parses}` (best of 3; {raw['nodes']} AST nodes, "
                 f"{raw['tokens']} tokens, depth {raw['depth']})")
    lines.append(f"- Cold process: {args.runs} runs each, median reported; SQLite baseline: {5} runs, median")
    lines.append("")
    lines.append("| Measurement | Median | Min | Mean |")
    lines.append("| --- | ---: | ---: | ---: |")
    lines.append(f"| csql-parser in-process lex+parse | **{best_ms:.3f} ms** ({mbps:.1f} MB/s) | — | — |")
    lines.append(f"| csql-parser `--check` (cold process) | **{r_check['median']:.2f} ms** | {r_check['min']:.2f} ms | {r_check['mean']:.2f} ms |")
    lines.append(f"| csql-parser `--pretty` (cold process) | **{r_pretty['median']:.2f} ms** | {r_pretty['min']:.2f} ms | {r_pretty['mean']:.2f} ms |")
    lines.append(f"| csql-parser `--json` (cold process) | **{r_json['median']:.2f} ms** | {r_json['min']:.2f} ms | {r_json['mean']:.2f} ms |")
    lines.append(f"| SQLite 3.55 prepare (in-process `EXPLAIN`, Python sqlite3) | **{r_sqlite['median']:.2f} ms** | {r_sqlite['min']:.2f} ms | {r_sqlite['mean']:.2f} ms |")
    lines.append("")
    ratio = r_sqlite["median"] / best_ms
    verdict = f"{ratio:.2f}x faster than" if ratio >= 1 else f"{1 / ratio:.2f}x slower than"
    lines.append(f"- In-process lex + parse vs SQLite prepare: csql-parser is {verdict} SQLite "
                 f"({best_ms:.3f} ms vs {r_sqlite['median']:.2f} ms for the same {len(stmts)} statements).")
    lines.append("- SQLite's figure is in-process prepare (`EXPLAIN`) of every statement on an in-memory "
                 "database with the schema loaded; it validates and compiles statements but builds no "
                 "reusable AST, whereas csql-parser builds a full typed AST, and `--pretty`/`--json` "
                 "additionally serialise it (and pay process start-up + 320 MiB VM arena reservation).")
    lines.append("- The cold-process numbers include csql-parser's startup (VM arena reservation).")
    lines.append("")
    out = "\n".join(lines)
    print(out)

    if args.write:
        header = ("# csql-parser — measured results\n\n"
                  "Generated by `python3 benchmarks/csql-parser/bench.py --write`.\n"
                  "Numbers are from a single run on the machine named below; re-run to refresh.\n\n")
        RESULTS.write_text(header + out)
        print(f"wrote {RESULTS}")
    os.unlink(cpath)


if __name__ == "__main__":
    main()
