# cdbstudio benchmarks

Measured on **macOS arm64** (Apple Silicon MacBook Pro, macOS 27.2.1), C+ **0.3.3-alpha**
release build (`c+ build --release --sanitize=none`), `cdbstudio 1.0.0`.
Baselines are the tools that ship with macOS: `/usr/bin/sqlite3` (SQLite 3.49) and
CPython 3.14's `sqlite3` / `csv` / `json` modules.

## Method

`python3 benchmarks/cdbstudio/bench.py --rows 50000 --repeat 5` (from the repo root)

- Generates a deterministic 50,000-row / 3.03 MB CSV (`id, name, email, status, qty, price`),
  imports it into SQLite once, then times whole subprocess invocations with
  `time.perf_counter()` — **median of 5 runs** (import, GUI render: 1–3 runs).
- `cdbstudio` and the baseline run the same query and produce equivalent data; the
  script asserts the results before reporting.
- Run on the same machine, back-to-back, no network.

## Results (50,000 rows)

| Benchmark | cdbstudio | Baseline | Ratio | Verdict |
| --- | ---: | ---: | ---: | --- |
| CSV import (50,000 rows into SQLite, one transaction) | **71.59 ms** | `python sqlite3` `executemany` 77.90 ms | 0.92× | cdbstudio faster |
| Catalogue: list tables (cold start) | **20.03 ms** | `sqlite3 .tables` 8.64 ms | 2.32× | cdbstudio slower |
| Aggregate: `GROUP BY` over 50,000 rows | **30.96 ms** | `sqlite3` CLI 25.21 ms | 1.23× | slower |
| Query + JSON output (≤ 500 rows) | **21.36 ms** | `python sqlite3` + `json` 52.16 ms | 0.41× | cdbstudio faster |
| Export 50,000 rows to JSON file | **79.99 ms** | `python sqlite3` + `json` 154.56 ms | 0.52× | cdbstudio faster |
| CSV counted through SQL (in-memory import + `COUNT(*)`) | **68.47 ms** | `python csv.reader` count 67.02 ms | 1.02× | slower |
| CSV update + atomic write-back (`--save-csv`) | **103.31 ms** | `python csv` read + rewrite 83.09 ms | 1.24× | slower |
| Headless GUI frame render (1536×1020 BMP, cold process) | **34.72 ms** | — | — | SDL3 software renderer + full UI draw |
| Engine `--selftest` (16 in-process checks) | **17.29 ms** | — | — | process start dominates |

Raw JSON from the run: `benchmarks/cdbstudio/results.json`.

## Reading the numbers

- **Where cdbstudio wins**: it is a native binary, so queries that return structured output
  (table / JSON / CSV) avoid Python's interpreter start-up and per-row object cost. JSON
  output is ~2× faster than Python and a full 50k-row JSON export is ~1.9× faster.
- **Where cdbstudio is slower**: two places. First, cold start is ~20 ms versus the
  `sqlite3` CLI's 8.6 ms because cdbstudio links SDL3 and runs the full argument/engine
  setup before listing the catalogue. Second, CSV write-back is 1.24× slower than a plain
  Python read+rewrite because cdbstudio also runs the table through SQLite and writes
  atomically (temp file + rename) rather than truncating in place. The in-memory CSV
  import (1.02×) is essentially at parity with Python's `csv` module; SQLite's own
  engine dominates both.
- The SQL engine is the system `libsqlite3` in both cases, so query times differ only by
  process start-up and result formatting.

## Reproduce

```sh
cd apps/cdbstudio && ./build.sh
cd ../.. && python3 benchmarks/cdbstudio/bench.py --rows 50000 --repeat 5 --json benchmarks/cdbstudio/results.json
```
