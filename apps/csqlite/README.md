# csqlite — embedded relational SQL database in Modern C+

`csqlite` is a real, single-file relational database written from scratch in
Modern C+: a 4096-byte page pager with a rollback journal, a B+tree storage
engine, a hand-written SQL parser and executor with indexes and transactions,
a prepared-statement C API (shaped like SQLite's), and a CLI with a terminal
REPL. A database is one file; a crash mid-commit rolls back from the journal.

```
$ csqlite shop.db -f tests/csqlite/fixtures/shop.sql
$ csqlite shop.db "SELECT c.name, count(o.id) AS orders, round(sum(o.amount), 2) AS total
                   FROM customers c JOIN orders o ON o.customer_id = c.id
                   GROUP BY c.name ORDER BY total DESC LIMIT 4;"
+-------+--------+-------+
| name  | orders | total |
+-------+--------+-------+
| Grace | 2      | 290.25 |
| Ada   | 3      | 233.5  |
| Margaret | 2  | 112.49 |
| Linus | 2      | 75     |
+-------+--------+-------+
$ csqlite shop.db "EXPLAIN QUERY PLAN SELECT * FROM orders WHERE customer_id = 2;"
| SEARCH orders USING INDEX idx_orders_customer (customer_id=?) |
```

![csqlite terminal session](../../docs/screenshots/csqlite/session.png)

## What it does

- **Storage**: a single database file made of fixed 4096-byte pages. Page 0 is
  a header (`CSQLITE1` magic, page count, catalog root, change counter,
  checksum). Tables and indexes are B+trees whose leaves are linked; interior
  pages route by key. `INTEGER PRIMARY KEY` is the rowid; other keys are
  encoded into the index tree.
- **Transactions**: `BEGIN` / `COMMIT` / `ROLLBACK` plus implicit transactions
  for single statements. Before a page is first modified its original image is
  written to `<db>-journal` (`CSQLJRN1` header, page id + 4096-byte image per
  page, `CSQLEND1` trailer) and fsynced; a crash before commit leaves a hot
  journal that the next open rolls back. Advisory `fcntl` locks with a busy
  timeout let several processes read and take turns writing.
- **SQL**: `CREATE TABLE` / `DROP TABLE`, `CREATE [UNIQUE] INDEX` / `DROP INDEX`,
  `INSERT` (multi-row), `SELECT` (`DISTINCT`, `JOIN` inner/left/cross, `WHERE`,
  `GROUP BY`, `HAVING`, `ORDER BY`, `LIMIT`, `OFFSET`), `UPDATE`, `DELETE`,
  `BEGIN` / `COMMIT` / `ROLLBACK`, `EXPLAIN QUERY PLAN`, `PRAGMA`.
  Expressions: `CASE`, `CAST`, `LIKE`, `IN`, `BETWEEN`, `IS [NOT] NULL`,
  arithmetic/comparison/logical operators with three-valued logic.
  Aggregates: `count`, `sum`, `avg`, `min`, `max` (and `DISTINCT`).
  Scalar functions: `upper`, `lower`, `length`, `abs`, `coalesce`, `ifnull`,
  `typeof`, `round`, `substr`, `trim`, `ltrim`, `rtrim`.
- **Constraints**: `PRIMARY KEY`, `AUTOINCREMENT`, `UNIQUE`, `NOT NULL`,
  `DEFAULT`. `UNIQUE` treats NULLs as distinct, as SQLite does.
- **Planning**: the executor picks a rowid seek for `WHERE id = ?` on an
  `INTEGER PRIMARY KEY`, an index seek/range for conditions on indexed
  columns, or a full scan; `EXPLAIN QUERY PLAN` prints the choice.
- **C API**: `src/csqlite.h` declares an embeddable interface — `csqlite_open`,
  `csqlite_exec`, `csqlite_prepare`, `csqlite_bind_*`, `csqlite_step`,
  `csqlite_reset`, `csqlite_finalize`, `csqlite_column_*`, `csqlite_changes`,
  `csqlite_last_insert_rowid`, `csqlite_errmsg`, `csqlite_busy_timeout`,
  `csqlite_page_count`. `build.sh` compiles the engine as a linkable object
  (`bin/csqlite.o`) that a plain C program can link with the C+ runtime.
- **CLI**: batch mode (`-c`, `-f`, stdin), an interactive REPL, output modes
  `table`, `list`, `csv`, `json`, `line`, `--readonly`, `--stats`, `--bail`,
  `--header`/`--no-header`, `--separator`, `--nullvalue`, `--selftest` and dot
  commands (`.tables`, `.schema`, `.indexes`, `.dbinfo`, `.dump`, `.read`,
  `.mode`, `.headers`, `.quit`, `.help`).

![csqlite benchmark](../../docs/screenshots/csqlite/benchmark.png)

## Why C+

The storage engine is pointer bookkeeping over byte buffers, page offsets and
binary search in page slots, and new C+ code pays off there: bounds checks on
slices, a `Buf` RAII class for row encoding, struct returns, and the compiler's
warnings-as-errors keep the on-page layout honest. The whole engine, SQL
parser, CLI and C API live in about 9,700 lines of `.hp`/`.cp`/`.h` source under `src/`.

## Build

macOS / Linux:

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"   # or set CPLUS=/path/to/c+
cd apps/csqlite
./build.sh            # --release by default; --debug for -O0
```

`build.sh` produces `bin/csqlite` (the CLI), `bin/csqlite.o` (the embeddable
library object) and, on macOS arm64, copies the release binary to
`dist/csqlite-macos-arm64`.

Windows: `build.ps1` invokes `c+` when it is on PATH (`set CPLUS=...` to point
at it). The C+ 0.3.3-alpha toolchain currently ships macOS and Linux builds, so
on a machine without `c+` the script exits 1 with that explanation; the code
itself uses POSIX `pread`/`pwrite`/`fcntl` and needs a port of the pager before
a native Windows build is possible.

## Run

```sh
bin/csqlite shop.db -f tests/csqlite/fixtures/shop.sql
bin/csqlite shop.db "SELECT * FROM products ORDER BY price DESC LIMIT 3;"
bin/csqlite shop.db --mode json "SELECT city, count(*) AS n FROM customers GROUP BY city;"
bin/csqlite shop.db --mode csv --header "SELECT sku, price FROM products;"
bin/csqlite shop.db --readonly "SELECT count(*) FROM orders;"
bin/csqlite --selftest
echo "SELECT name FROM customers;" | bin/csqlite shop.db
bin/csqlite shop.db            # interactive REPL (try .help, .tables, .schema)
```

### Embedding

```c
#include "csqlite.h"

csqlite *db = 0;
csqlite_open("app.db", &db);
csqlite_exec(db, "CREATE TABLE IF NOT EXISTS t (id INTEGER PRIMARY KEY, name TEXT)", 0);

csqlite_stmt *ins = 0;
csqlite_prepare(db, "INSERT INTO t (name) VALUES (?)", &ins);
csqlite_bind_text(ins, 1, "ada", -1);
csqlite_step(ins);            /* CSQLITE_DONE */
csqlite_reset(ins);
csqlite_finalize(ins);
csqlite_close(db);
```

```sh
cc -I apps/csqlite/src app.c apps/csqlite/bin/csqlite.o \
   "$HOME/.capy/work/cplus-sdk/lib/libcplus_runtime.a" -o app
```

## Tests

```sh
python3 -m pytest tests/csqlite -q       # 58 tests
apps/csqlite/bin/csqlite --selftest      # 17 built-in checks
```

See [tests/csqlite/README.md](../../tests/csqlite/README.md) for what each file
covers (CLI, SQL, constraints, transactions with crash injection and a real
`SIGKILL`, multi-process concurrency, and the C API compiled with `cc`).

## Benchmark

`python3 benchmarks/csqlite/bench.py` runs the same workload twice: a C program
linked against `bin/csqlite.o` (in-process C API with prepared statements) and
CPython's `sqlite3` doing identical SQL in-process. Medians of 3 runs, 5,000
rows, a table with a TEXT index and an INTEGER index on this Apple Silicon
MacBook Pro:

| Test | csqlite ms | sqlite3 (Python) ms | csqlite / sqlite3 |
| --- | ---: | ---: | ---: |
| `bulk_insert` (5,000 rows, one transaction) | 11.27 | 13.56 | 0.83x |
| `autocommit_insert` (one fsync per row) | 97.04 | 89.25 | 1.09x |
| `indexed_point_lookup` (5,000 TEXT lookups) | 17.35 | 35.11 | 0.49x |
| `indexed_range_count` (200 index range counts) | 17.17 | 1.98 | 8.67x |
| `scan_aggregate` (full scan count/sum) | 0.74 | 0.34 | 2.22x |
| `rowid_point_lookup` (5,000 rowid lookups) | 13.41 | 41.47 | 0.32x |
| `indexed_update` (5,000 indexed updates, one transaction) | 16.95 | 9.99 | 1.70x |

Geometric mean ratio across the seven tests: **1.25x**. csqlite is faster on
three tests (the two point-lookup tests and bulk insert, where the Python
wrapper overhead dominates the baseline) and slower on four — notably the
index range count, where sqlite3's covering index counts entries without
visiting the table rows. Full method, host and ratios:
[benchmarks/csqlite/results.md](../../benchmarks/csqlite/results.md).

## File format

```
page 0      header: "CSQLITE1" magic, page size 4096, page count, catalog root,
            change counter, flags, checksum
catalog     B+tree of text rows, one per table ("T|name|root|ncols|cols...")
            and per index ("I|name|table|root|unique|auto|ncols|cols...")
tables      B+tree keyed by rowid (i64), each leaf cell = [rowid][record]
indexes     B+tree keyed by (encoded column values, rowid)
journal     <db>-journal: "CSQLJRN1", (page id u32 + 4096-byte original) per
            dirtied page, "CSQLEND1"; written and fsynced before the first
            database page write of a transaction
```

## Known gaps

This is a first release of a real engine, not a drop-in SQLite replacement.
Honest limits:

- **No subqueries, `UNION`/`INTERSECT`/`EXCEPT`, CTEs, views, triggers, or
  `ALTER TABLE`.** No `VACUUM`; deleted pages are not put on a freelist and are
  not reused, so a database that churns rows grows monotonically.
- **No foreign-key enforcement.** `PRAGMA foreign_keys` is accepted but is a
  no-op; the only journal mode is `delete` (`PRAGMA journal_mode` reports it).
- **Row size limit**: a single record cell is capped at 1800 bytes (about
  1800 bytes of encoded row); larger rows fail with `row too large`. Index keys
  are capped at 1024 bytes.
- **Query execution is materialised**: a `SELECT` collects its result rows in
  memory before the CLI or API reads them, so very large result sets cost RAM.
- **A statement error inside an explicit transaction rolls back the whole
  transaction** (SQLite keeps the transaction open and rolls back only the
  statement).
- **Rowids are reused after deletes** unless the table uses
  `AUTOINCREMENT` (which keeps a sequence so ids are never reused).
- **Read-only open refuses a database with a hot journal** rather than
  replaying or ignoring it.
- With several processes writing, csqlite serialises on a whole-file lock; the
  loser waits up to the busy timeout, then returns `SQLITE_BUSY`.
- The CLI's `--mode table` computes column widths per query (fine for small
  results, visibly slower for thousands of wide rows).
- The SQL parser here is self-contained; if the repo's `csql-parser` project
  grows a compatible AST, csqlite could share it.

## Layout

```
apps/csqlite/src/csqlite.h       public C API header
apps/csqlite/src/util.hp         Buf, arena, Val type/affinity, varint, byte order
apps/csqlite/src/pager.hp        4096-byte page cache, journal, locks, header page
apps/csqlite/src/btree.hp        B+tree pages: split, seek, cursor, insert/delete
apps/csqlite/src/sql.hp          lexer, AST, recursive-descent parser
apps/csqlite/src/engine.hp       catalog, records, expressions, executor, C API
apps/csqlite/src/csqlite.cp      CLI, REPL, output modes, dot commands, selftest
apps/csqlite/src/csqlite_lib.cp  library entry point (engine without main)
apps/csqlite/build.sh            macOS/Linux build (CLI + bin/csqlite.o)
apps/csqlite/build.ps1           Windows build script
apps/csqlite/dist/               release binary (macos-arm64)
```
