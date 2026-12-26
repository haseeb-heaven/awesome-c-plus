# csqlite tests

```sh
python3 -m pytest tests/csqlite -q
```

The suite builds `apps/csqlite/bin/csqlite` and the linkable library object
`apps/csqlite/bin/csqlite.o` through `build.sh` when they are missing, then
drives the real binary and the public C API. All databases live in pytest
`tmp_path` folders; no network access is needed.

58 tests across six files:

* `test_cli.py` (17) — CLI surface: `--help`, `--version`, `--selftest` (17
  built-in checks), `-c`/`-f`, stdin scripts, interactive `.dot` commands
  (`.tables`, `.schema`, `.indexes`, `.dbinfo`, `.dump`, `.read`, `.mode`),
  output modes (`table`, `list`, `csv`, `json`, `line`), `--header`,
  `--separator`, `--nullvalue`, `--stats`, `--bail`/`--no-bail`, `--readonly`,
  exit codes and usage errors.
* `test_sql.py` (15) — SQL behaviour: expressions, `CASE`, `CAST`, `LIKE`,
  `IN`, `BETWEEN`, `IS NULL`, scalar functions, aggregates (with `DISTINCT`),
  `GROUP BY`/`HAVING`, `ORDER BY`, `LIMIT`/`OFFSET`, `DISTINCT`, inner/left/cross
  joins, `EXPLAIN QUERY PLAN`, `DROP`, `AUTOINCREMENT`.
* `test_constraints.py` (10) — `PRIMARY KEY`, `UNIQUE` (NULLs stay distinct),
  `NOT NULL`, `DEFAULT`, rowid aliasing for `INTEGER PRIMARY KEY`, unique
  indexes, too-large rows and duplicate-key rejection.
* `test_transactions.py` (11) — `BEGIN`/`COMMIT`/`ROLLBACK`, rollback of a
  failed statement inside an explicit transaction, implicit transactions for
  single statements, journal file lifecycle, crash safety using the pager's
  test seams (`CSQLITE_CRASH_AFTER_JOURNAL=1` exits 77 after the journal is
  fsynced, `CSQLITE_CRASH_MID_WRITE=1` exits 78 mid-commit) plus a real
  `SIGKILL` mid-transaction; all leave a database that reopens with the
  committed rows intact and a hot journal recovered; read-only open refuses a
  hot journal.
* `test_concurrency.py` (4) — two competing writer processes and four readers
  (the counter total is exact after the run), three processes inserting rows
  concurrently, readers during a large commit see a consistent snapshot, and
  busy-timeout behaviour under lock contention.
* `test_c_api.py` (1) + `c_api_test.c` — compiles a plain C program against
  `src/csqlite.h`, `bin/csqlite.o` and the C+ runtime archive
  (`~/.capy/work/cplus-sdk/lib/libcplus_runtime.a`, override with
  `CSQLITE_CPLUS_RUNTIME`), then exercises open/close, `exec`, prepared
  statements with bound parameters and `reset`, column accessors, `changes`,
  `last_insert_rowid`, error messages, read-only open, page count/size and the
  version functions. If the runtime archive is missing that test is skipped.
