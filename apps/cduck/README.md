# cduck — analytical SQL engine in Modern C+

`cduck` is a from-scratch columnar SQL engine written in Modern C+ (default
safe mode, no `--legacy-c`). It reads **CSV** files and a **Parquet subset**
into typed column vectors, runs `SELECT` queries through a batch-at-a-time
(vectorized) operator pipeline — filter, hash join, hash aggregation, window
functions, distinct, sort, limit — and prints aligned tables, JSON, NDJSON or
CSV. It ships as a CLI and as an embeddable static library (`libcduck.a`).

![cduck terminal session](docs/screenshots/cduck/session.png)

*Header image: `docs/screenshots/cduck/session.png` — `--version`, `--selftest`,
a three-table join with `GROUP BY`/`HAVING`, a window function over a Parquet
file, `EXPLAIN ANALYZE`, and JSON output.*

## Why C+

- **Native columnar pipeline in one static translation unit.** The engine is
  split into readable `.hp` modules included by `src/cduck.cp`; the C+ compiler
  emits Clang/LLVM-optimised code with its normal safe-mode checks on.
- **No external libraries.** CSV parsing, the Parquet reader (Thrift compact
  metadata, Snappy decompression, RLE/bit-packed hybrid levels and dictionary
  decoding), the SQL parser, the vectorized executor and the output formatters
  are all implemented in C+ using only the standard C library and `libm`.
- **C ABI at the edge.** The same engine source builds a C-callable static
  library (`cduck.h` + `libcduck.a`), so a plain C program can run analytical
  queries over a CSV/Parquet file.

## Build and run

Requirements: the C+ toolchain (`c+` 0.4.0-alpha, macOS arm64 or Linux) and a
host C compiler. Clang/LLVM is the backend.

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"   # or have c+ on PATH
apps/cduck/build.sh          # builds bin/cduck + dist/libcduck.a
apps/cduck/bin/cduck --version
apps/cduck/bin/cduck --selftest
```

`build.sh` (macOS / Linux, honours `$CPLUS`) produces:

| Output | Path |
| --- | --- |
| CLI binary | `apps/cduck/bin/cduck` |
| Release binary (macOS arm64) | `apps/cduck/dist/cduck-macos-arm64` |
| Static library + headers | `apps/cduck/dist/libcduck.a`, `apps/cduck/dist/libcduck-macos-arm64.a`, `apps/cduck/dist/cduck.h` |

Windows: `build.ps1` calls the same `c+ build` command for `bin\cduck.exe`.
It has **not** been validated on Windows from this macOS host (the code is
plain C over the C standard library and `libm`, and the Parquet/CSV readers use
only portable code, so it is expected to work with the Windows C+ SDK build;
treat that as untested).

## CLI

```
cduck [options] [SQL]
cduck [options] --file query.sql
cduck --repl
```

| Option | Meaning |
| --- | --- |
| `-f, --file FILE` | read SQL from FILE (`-` for stdin); statements end with `;` |
| `-t, --table NAME=PATH` | register a CSV or Parquet file as table `NAME` |
| `-F, --format FMT` | `table` (default), `json`, `ndjson`, `csv` |
| `--no-header` | omit the header row in `table` and `csv` output |
| `--explain` | print the plan (with estimates) instead of executing |
| `--explain-analyze` | execute and print per-operator rows and time |
| `-r, --repl` | interactive REPL (SQL read until `;`, `\q` quits) |
| `--selftest` | run 27 built-in engine checks |
| `-h, --help`, `-V, --version` | help / `cduck 1.0.0` |

When SQL is omitted and stdin is not a terminal, the query is read from stdin.
Exit codes: `0` success, `1` SQL/runtime error, `2` usage error. Errors go to
stderr as `cduck: error: …`.

### Querying files

Tables come from four equivalent forms:

```sql
FROM 'employees.csv'                    -- by extension (.csv / .parquet / .pq)
FROM read_csv('employees.csv')
FROM read_parquet('employees.parquet')
FROM employees                          -- registered with --table employees=employees.csv
```

### Examples

```sh
cduck --table emp=employees.csv --table dep=departments.csv \
  "SELECT e.dept, COUNT(*) AS people, ROUND(AVG(e.salary), 0) AS avg_salary, d.location
   FROM emp e JOIN dep d ON e.dept = d.dept
   GROUP BY e.dept, d.location HAVING COUNT(*) >= 2
   ORDER BY avg_salary DESC"

cduck "SELECT name, dept, salary,
              RANK() OVER (PARTITION BY dept ORDER BY salary DESC NULLS LAST) AS rnk
       FROM read_parquet('employees.parquet')
       WHERE dept IN ('eng','sales') ORDER BY dept, rnk LIMIT 6"

cduck --explain-analyze \
  "SELECT region, COUNT(*) AS n, SUM(units * price) AS revenue
   FROM 'sales.csv' GROUP BY region ORDER BY revenue DESC LIMIT 3"

cduck -F json "SELECT region, COUNT(*) AS n FROM 'sales.csv' GROUP BY region ORDER BY region"
```

`EXPLAIN` output is a tree with `est_rows`; `EXPLAIN ANALYZE` adds the actual
rows each operator produced and its (inclusive) elapsed time:

```
EXPLAIN ANALYZE
Output  [rows=3, time=0.021 ms]
-> Limit limit 3  [rows=3, time=0.020 ms]
  -> Sort [revenue DESC]  [rows=4, time=0.019 ms]
    -> Projection [region, n, revenue]  [rows=4, time=0.016 ms]
      -> HashAggregate (groups=1, aggregates=2)  [rows=4, time=0.014 ms]
        -> Scan 'sales.csv' (csv, 80 rows, 6 cols)  [rows=80, time=0.000 ms]
```

## SQL surface

Supported statements: `SELECT …` and `EXPLAIN [ANALYZE] SELECT …`, separated by
`;` in `--file` / stdin scripts and in the REPL.

### Feature and compatibility matrix

| Area | Status | Details / honest gaps |
| --- | --- | --- |
| CSV input | ✅ Full | Header row (BOM stripped, duplicate names suffixed `_1`, empty names → `colN`), RFC-4180 quoting with `""` escapes and embedded newlines, CRLF/LF, blank lines skipped. Types inferred per column: `int` → `double` → `bool` (`true`/`false`) → `string`. Empty unquoted cell = `NULL`; quoted empty = `''`. Leading-zero numbers become integers. |
| Parquet input | ✅ Subset | Flat `OPTIONAL`/`REQUIRED` columns of `BOOLEAN`, `INT32`, `INT64`, `FLOAT`, `DOUBLE`, `BYTE_ARRAY` (as string); `UNCOMPRESSED` and `SNAPPY`; `PLAIN`, `RLE` (booleans), `RLE_DICTIONARY`, `PLAIN_DICTIONARY`; data page v1 and v2; multiple row groups and pages; nulls through definition levels. |
| Parquet gaps | ❌ Not supported | Nested/repeated columns, `INT96`, `FIXED_LEN_BYTE_ARRAY`, codecs other than UNCOMPRESSED/SNAPPY (GZIP, ZSTD, BROTLI, LZ4), `DELTA_*` and `BYTE_STREAM_SPLIT` encodings. Unsupported files fail with a clear diagnostic instead of producing wrong data. |
| Columnar execution | ✅ | Typed column vectors, 1024-row batches; scan/filter/project/join/aggregate/window operate batch-at-a-time. Sort, distinct and output materialize. |
| `SELECT` / projection / aliases | ✅ | Expressions, `*`, `t.*`, implicit and `AS` aliases, `DISTINCT`. |
| `WHERE` | ✅ | Three-valued logic (`AND`/`OR`/`NOT`, comparisons with NULL → NULL), `IS [NOT] NULL`, `[NOT] IN`, `[NOT] BETWEEN`, `[NOT] LIKE`/`ILIKE` (`%`, `_`). |
| Expressions | ✅ | Arithmetic `+ - * / %`, `||` string concatenation, comparisons `= <> != < <= > >=`, `CASE` (searched and simple), `CAST`. `/` always performs floating-point division; division or modulo by zero yields `NULL`. |
| Scalar functions | ✅ | `abs`, `round(x[,n])`, `floor`, `ceil`, `sqrt`, `power`, `mod`, `length` (Unicode characters), `upper`, `lower` (ASCII case), `substr(s,start[,len])` (negative start counts from the end), `trim`, `ltrim`, `rtrim`, `replace`, `concat`, `coalesce`, `nullif`, `ifnull`, `greatest`, `least`, `typeof`. |
| Aggregates | ✅ | `count(*)`, `count(expr)`, `sum`, `avg`, `min`, `max`, `COUNT(DISTINCT expr)`; `GROUP BY` columns, expressions, ordinals and aliases; `HAVING`. Empty input: no `GROUP BY` returns one row (`count` 0, others NULL); with `GROUP BY` returns no rows. |
| Joins | ✅ | `INNER`, `LEFT [OUTER]`, `RIGHT [OUTER]`, `FULL [OUTER]`, `CROSS`, comma joins; `ON` (equi predicates become a hash join with a residual non-equi filter; non-equi-only joins use nested loops) and `USING (...)` (right-side duplicate columns are dropped). |
| Sorting / paging | ✅ | Multi-key `ORDER BY` with `ASC`/`DESC` and `NULLS FIRST`/`NULLS LAST` (default: NULLS LAST for ASC, NULLS FIRST for DESC), ordinals and select aliases, `LIMIT`, `OFFSET`. |
| Window functions | ✅ | `row_number`, `rank`, `dense_rank`, `ntile`, `lag`, `lead`, `first_value`, `last_value`, and window aggregates `sum`/`avg`/`count`/`min`/`max`; `PARTITION BY` and multi-key `ORDER BY`. Default frame: `RANGE UNBOUNDED PRECEDING … CURRENT ROW` with peers when ordered, whole partition otherwise. `ROWS` frames with any of `UNBOUNDED`/`n PRECEDING`/`CURRENT ROW`/`n FOLLOWING`; `RANGE` with `UNBOUNDED`/`CURRENT ROW` only. Window functions over aggregates (`SUM(SUM(x)) OVER (…)`) and in `ORDER BY` work. |
| `EXPLAIN` | ✅ | Plan tree with operator details and `est_rows`; `EXPLAIN ANALYZE` (or `--explain-analyze`) reports measured rows and inclusive time per operator. |
| Subqueries / CTEs | ❌ Not supported | `IN (SELECT …)`, scalar subqueries, `WITH` and derived tables are rejected with a clear message. |
| Set operations | ❌ Not supported | `UNION`, `INTERSECT`, `EXCEPT` are rejected. |
| DML / DDL | ❌ Not supported | `INSERT`, `UPDATE`, `DELETE`, `CREATE TABLE`, `COPY` — cduck is a read-only query engine over files. |
| Window gaps | ❌ | `RANGE` with numeric offsets, `DISTINCT` inside window aggregates, `EXCLUDE` frames, named `WINDOW` clauses and `GROUPING SETS`/`ROLLUP`/`CUBE`. |
| Data types | ⚠️ Limited | Four value types: `bool`, `int` (64-bit), `double`, `string`, plus NULL. Parquet date/timestamp logical types are read as their raw integer representation (no calendar functions). |
| JOIN … USING/NATURAL | ✅ USING / ❌ NATURAL | `NATURAL JOIN` is not supported. |

### Dialect notes

- `LIKE` is case-sensitive; use `ILIKE` for case-insensitive matching (no
  `ESCAPE` clause).
- `CAST(3.9 AS INT)` truncates toward zero (like SQLite; DuckDB rounds).
  Invalid numeric strings cast to `NULL` instead of raising.
- Column comparison is permissive between numeric types and between a number
  and a numeric-looking string (`id = '42'` works); string vs number that is
  not numeric is an error.
- Grouping and join keys treat `1` (int) and `1.0` (double) as equal; `NULL`
  groups with `NULL` (SQL standard semantics) while `= NULL` evaluates to NULL.

## Embedding: the C library

`build.sh` compiles `src/cduck_embed.cp` to an object and archives it as
`dist/libcduck.a` (plus `dist/cduck.h`). The public API is three query
functions that take a CSV/Parquet path (registered under its base name, e.g.
`sales.csv` → table `sales`) and write JSON, CSV or table text into a caller
buffer:

```c
#include "cduck.h"
char out[65536], err[512];
int rc = cduck_query_json("sales.csv",
                          "SELECT region, SUM(units) AS u FROM sales GROUP BY region",
                          out, (int)sizeof out, err, (int)sizeof err);
/* rc: 0 ok, -1 SQL/runtime error (err has the message), -2 buffer too small */
```

Link on macOS with the C+ runtime archives:

```sh
cc -I apps/cduck/src myprog.c apps/cduck/dist/libcduck.a \
   -L "$HOME/.capy/work/cplus-sdk-0.4.0/lib" -lcplus_runtime -lcplus_safecrt -lcplus_hardened -lm
```

`tests/cduck/embed/embed_demo.c` and `embed_overflow.c` are compiled against the
archive by the test-suite.

## Tests

```sh
python3 -m pytest tests/cduck -q
```

- **130 tests pass** with the standard library only (plus `cc` for the library
  tests); **63 DuckDB oracle tests are skipped** unless the `duckdb` Python
  package is available. With `duckdb` installed, 62 of those 63 also pass (the
  remaining one is a documented dialect difference, see above).
- Coverage: CLI contract (`--help`, `--version`, `--selftest`, stdin, `--file`,
  REPL, usage errors), SQL semantics cross-checked against SQLite 3.54 on the
  same CSV fixtures (63 queries) and DuckDB, Parquet parity between
  CSV ⇄ snappy-dictionary Parquet ⇄ plain/uncompressed Parquet, CSV edge cases
  (quoting, embedded newlines, BOM, CRLF, duplicate headers, type inference,
  malformed files), output formats, `EXPLAIN`/`EXPLAIN ANALYZE`, 27 negative
  SQL tests, and the embeddable library.
- Fixtures live in `tests/cduck/fixtures/` and are committed;
  `tests/cduck/make_fixtures.py` regenerates them (needs `pyarrow` for the
  Parquet files). Details in `tests/cduck/README.md`.

## Benchmarks

`benchmarks/cduck/bench.py` generates a deterministic 200,000-row `orders`
CSV (8.6 MB) and a 20,000-row `customers` CSV, then times six analytical
queries. cduck runs as a fresh CLI process per query (so its time includes CSV
parsing and output formatting); SQLite and DuckDB load the CSV once and are
timed on the query only. Median of 3 runs, Apple Silicon MacBook Pro (arm64):

| Query | cduck | SQLite 3.54 | vs SQLite | DuckDB | vs DuckDB |
| --- | ---: | ---: | ---: | ---: | ---: |
| `filter_count` | 279.0 ms | 13.3 ms | 21.04x slower | 0.9 ms | 310.6x slower |
| `agg_group` | 360.0 ms | 155.7 ms | 2.31x slower | 22.8 ms | 15.8x slower |
| `agg_having_limit` | 304.3 ms | 150.6 ms | 2.02x slower | 43.5 ms | 7.0x slower |
| `join_agg` | 389.6 ms | 852.7 ms | **0.46x (faster)** | 20.5 ms | 19.0x slower |
| `window_rank` | 486.2 ms | 77.8 ms | 6.25x slower | 6.5 ms | 74.5x slower |
| `distinct_sort` | 455.0 ms | 455.2 ms | 1.00x | 14.3 ms | 31.9x slower |

Ingestion floor: `SELECT COUNT(*) FROM orders` takes **252.5 ms** in cduck
(CSV parse + count), which bounds every query. cduck is a from-scratch engine
that reparses CSV per invocation; it beats the in-memory SQLite table on the
hash-join aggregation and matches it on the distinct/sort, and it is slower
than both mature engines everywhere else. Full method, queries and notes:
[`benchmarks/cduck/results.md`](../../benchmarks/cduck/results.md).

Reproduce (add `--write` to refresh `results.md`):

```sh
python3 benchmarks/cduck/bench.py --write
pip install duckdb   # optional, adds the DuckDB column in the same interpreter
```

## Project layout

```
apps/cduck/
  src/cduck.cp           CLI entry point (argument parsing, REPL, --selftest, scripts)
  src/cduck_embed.cp     library entry point (cduck_query_json/csv/table, cduck_version)
  src/cduck.h            public C API for the embedded library
  src/cduck_engine.hp    umbrella include for the engine modules
  src/cduck_base.hp      value types, tracked pools, string buffers, hashing, errors
  src/cduck_ast.hp       AST node definitions
  src/cduck_lex.hp       SQL tokenizer
  src/cduck_parse.hp     recursive-descent SQL parser
  src/cduck_col.hp       column vectors, batches, tables, string interning
  src/cduck_csv.hp       CSV reader with type inference
  src/cduck_parquet.hp   Parquet subset reader (Thrift compact, Snappy, RLE hybrid)
  src/cduck_eval.hp      schema binding and vectorized expression evaluation
  src/cduck_plan.hp      plan nodes, expression labels/equality/rewrites
  src/cduck_ops.hp       pull-based operators: scan, filter, project, join, agg, window, distinct, sort, limit
  src/cduck_query.hp     planner + statement executor
  src/cduck_out.hp       table/JSON/NDJSON/CSV formatters and plan printer
  build.sh / build.ps1 / run.sh
  dist/                  release binary + static library + header
tests/cduck/             pytest suite, fixtures, embeddable-C demos, README
benchmarks/cduck/        bench.py + measured results.md
docs/screenshots/cduck/  session.png
```
