# cduck tests

```sh
python3 -m pytest tests/cduck -q
```

`test_cduck.py` builds `apps/cduck/bin/cduck` (and `dist/libcduck.a`) through
`apps/cduck/build.sh` when the binary is missing or older than the sources, then
drives the real CLI with fresh processes. The standard run needs only the
Python standard library and a C compiler (`cc`) for the library tests;
**130 tests pass** and **63 DuckDB oracle tests skip** when `duckdb` is not
installed.

Optional: install the `duckdb` Python package in the same interpreter and the
same queries are additionally cross-checked against DuckDB (**62 more pass**;
one query is skipped as a documented dialect difference — SQLite and cduck
truncate `CAST(3.9 AS INTEGER)` to 3 while DuckDB rounds to 4).

What is covered:

* **CLI contract** — `--help`, `--version`, `--selftest` (27 internal checks),
  stdin queries, `--file` with multiple statements/comments, `-f -`, the REPL,
  `--table NAME=PATH` and `--table=NAME=PATH`, `read_csv()`/`read_parquet()`,
  table output with `--no-header`, and usage errors (exit 2).
* **SQL semantics vs SQLite 3.54** — 63 queries run on the same CSV fixtures:
  projections, filters, NULL three-valued logic, `LIKE`, `CASE`, `CAST`,
  string/numeric functions, `DISTINCT`, `ORDER BY` with NULL placement,
  `LIMIT`/`OFFSET`, aggregates with `GROUP BY`/`HAVING`/`COUNT(DISTINCT)`,
  group-by expressions/ordinals/aliases, inner/left/right/full/cross/theta
  joins and `USING`, window functions (`row_number`, `rank`, `dense_rank`,
  `ntile`, `lag`, `lead`, `first_value`, `last_value`, running and framed
  aggregates, windows over aggregates and in `ORDER BY`).
* **Parquet subset** — `employees.parquet` (snappy + dictionary, three row
  groups) equals the CSV; `employees_plain.parquet` (uncompressed, PLAIN, data
  page v2, RLE booleans) equals the snappy file; `sales.parquet` (INT32,
  FLOAT32/FLOAT64, nulls) matches `sales.csv`; Parquet ⋈ CSV joins; negative
  tests for unsupported codec (gzip), bad magic, truncated and empty files.
* **CSV edge cases** — quoted commas, doubled quotes, embedded newlines,
  BOM, CRLF, blank lines, quoted empty vs unquoted empty (NULL), duplicate
  headers, bool inference, ragged rows, empty file, unterminated quote.
* **Output formats** — aligned table + row count, JSON types, NDJSON, CSV
  quoting, `--no-header`.
* **`EXPLAIN` / `EXPLAIN ANALYZE`** — operator tree, `est_rows`, actual rows
  and timing, `--explain` flag without execution output.
* **27 negative SQL tests** — syntax errors, unknown column/table/function,
  ambiguous columns, aggregates/windows in `WHERE`, non-grouped columns,
  nested aggregates, wrong arity, subqueries/UNION rejected, negative LIMIT,
  bad ORDER/GROUP positions, JOIN without condition, RANGE offsets, etc. Each
  asserts exit code 1 (never a crash) and a diagnostic on stderr.
* **Embedded library** — `embed/embed_demo.c` and `embed/embed_overflow.c` are
  compiled with `cc` against `dist/libcduck.a`, cover JSON output from CSV and
  Parquet, error propagation, the `-2` buffer-too-small return and
  `cduck_version()`.

Fixtures live in `fixtures/` and are committed so the test-suite is offline.
Regenerate them (needs `pyarrow`) with:

```sh
python3 tests/cduck/make_fixtures.py
```

| Fixture | What it exercises |
| --- | --- |
| `employees.csv`, `departments.csv`, `sales.csv` | typed CSV fixtures (nulls, bools, doubles, strings, 80-row sales) |
| `employees.parquet` | snappy + dictionary, 3 row groups (5/5/2) |
| `employees_plain.parquet` | uncompressed, PLAIN values, data page v2, RLE booleans |
| `sales.parquet` | INT32, FLOAT32, FLOAT64, string dictionary, nulls |
| `employees_gzip.parquet` | unsupported codec (negative test) |
| `bad_magic.parquet` | not a Parquet file (negative test) |
