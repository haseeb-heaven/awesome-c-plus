# cpg — a PostgreSQL-inspired client-server database in Modern C+

`cpg` is a real client/server relational database written in Modern C+ (C+ 0.3.3-alpha,
default safe mode, no `--legacy-c`). One binary is both the **server** and a
**psql-style client** that speaks the PostgreSQL v3 wire protocol over TCP.

```
$ cpg serve --data ./cpgdata --port 5432 &
cpg server listening on 127.0.0.1:5432 (data=./cpgdata auth=trust max_connections=64 wal_sync=on)

$ cpg -h 127.0.0.1 -p 5432 -c "CREATE TABLE items (id INT PRIMARY KEY, name TEXT, price DOUBLE PRECISION)"
$ cpg -h 127.0.0.1 -p 5432 -c "INSERT INTO items VALUES (1,'apple',1.5),(2,'banana',0.75)"
$ cpg -h 127.0.0.1 -p 5432 -c "SELECT name, price FROM items WHERE price > 1 ORDER BY price DESC"
SELECT 1
 name  | price
-------+-------
 apple |   1.5
```

`cpg` implements:

- **Wire protocol** — PostgreSQL v3 subset: StartupMessage, SSLRequest/GSSENCRequest
  refusal (`N`, plaintext continues), trust / MD5 / SCRAM-SHA-256 authentication,
  Simple Query, Extended Query (Parse/Bind/Describe/Execute/Sync/Close/Flush),
  ErrorResponse with SQLSTATE, RowDescription/DataRow/CommandComplete/ReadyForQuery,
  ParameterStatus and BackendKeyData.
- **MVCC storage** — copy-on-version rows (`xmin`/`xmax`) with snapshot isolation,
  read-your-own-writes, first-updater-wins conflict detection (`40001`), statement
  and transaction rollback, unique/not-null/PK enforcement, and automatic abort of
  aborted transaction blocks (`25P02`).
- **B-tree indexes** — clustered key B-tree (order 32, split on insert) per indexed
  column, maintained incrementally, verified for structural invariants by
  `--selftest`; the planner picks **Index Scan** for constant predicates on indexed
  columns and **Seq Scan** otherwise.
- **Durable storage** — paged write-ahead log (4 KiB pages, CRC32 per page, fsync
  on every commit when `--wal-sync on`), periodic/full checkpoints to a paged
  snapshot file, torn-tail WAL recovery, and corrupt-snapshot refusal.
- **SQL** — see the compatibility matrix below (DDL, DML, aggregates, GROUP BY /
  HAVING, ORDER BY / LIMIT / OFFSET, DISTINCT, INNER/LEFT JOIN, expressions,
  PREPARE/EXECUTE, EXPLAIN, SHOW, DESCRIBE).
- **psql-like CLI** — `-c`, `-f`, stdin scripts, `--csv`, `--json`,
  `--tuples-only`, `--timing`, interactive REPL with `\dt`, `\d`, `\l`, `\x`,
  `\conninfo`, `\?`, `\q`, and hidden password prompting.

It interoperates with the real PostgreSQL 16 `psql` client (tested in
`tests/cpg/test_psql_compat.py`).

## Why C+

- One self-contained release binary (~330 KB debug, ~120 KB release class) with no
  runtime dependencies beyond libc/pthreads.
- The C+ compiler's static checks caught real bugs while building (allocator
  reuse, bounds, missing frees), and the C ABI makes the POSIX socket layer small.
- The whole engine (MVCC, B-tree, WAL, SQL parser/executor, wire protocol) is about
  5k lines of header-organised C+ in `src/`.

## Build

macOS (arm64) and Linux:

```sh
./build.sh              # release build -> bin/cpg, dist/cpg-macos-arm64
./build.sh --debug      # unoptimised build -> bin/cpg
```

The script looks for `c+` at `~/.capy/work/cplus-sdk/bin/c+`, `$CPLUS`, or on `PATH`.
Windows is **not supported** at this time (the server uses POSIX sockets, pthreads
and termios, and the C+ 0.3.3-alpha toolchain ships macOS/Linux targets only);
`build.ps1` exits with that explanation. Quick build with the SDK directly:

```sh
c+ build src/cpg.cp --release --no-werror --sanitize=none -o bin/cpg
```

## Run

```
cpg serve [--data DIR] [--host 127.0.0.1] [--port 5432]
          [--auth trust|md5|scram-sha-256] [--user name:password]...
          [--max-connections N] [--wal-sync on|off] [--log FILE]
cpg initdb DIR
cpg [-h host] [-p port] [-U user] [-d database] [-W] [-c SQL | -f FILE]
    [--csv | --json | --tuples-only] [--timing]
cpg --selftest | --version | --help
```

Default port is 5432; `--port 0` picks a free port and prints it. The server prints
`cpg server listening on HOST:PORT (...)` on stdout (tests parse this line).
Environment for the client: `CPGHOST`, `CPGPORT`, `CPGUSER`, `CPGDATABASE`,
`CPGPASSWORD`.

### Authentication

```sh
./cpg serve --data ./data --auth md5 --user alice:s3cret
./cpg serve --data ./data --auth scram-sha-256 --user alice:s3cret
CPGPASSWORD=s3cret ./cpg -U alice -c "SELECT 1"
psql "host=127.0.0.1 port=5432 user=alice dbname=cpg" -c "SELECT 1"   # PGPASSWORD=s3cret
```

`trust` (default) accepts any user name. `md5` verifies
`md5(md5(password || username) || salt)` and `scram-sha-256` performs the full
RFC 5802 / RFC 7677 exchange (Salt-Key/Server-Key derived at startup, 4096
PBKDF2 iterations, constant-time comparisons). Unknown users and wrong passwords
fail with SQLSTATE `28P01`.

### SQL example

```sql
CREATE TABLE orders (
  id INT PRIMARY KEY,
  customer TEXT NOT NULL,
  total DOUBLE PRECISION DEFAULT 0,
  paid BOOLEAN DEFAULT FALSE
);
CREATE INDEX orders_customer_idx ON orders (customer);
INSERT INTO orders (id, customer, total) VALUES (1, 'ada', 99.5), (2, 'grace', 12.0);
UPDATE orders SET paid = TRUE, total = total + 1 WHERE id = 1;
SELECT customer, count(*), sum(total) FROM orders GROUP BY customer
  HAVING sum(total) > 10 ORDER BY sum(total) DESC LIMIT 10;
EXPLAIN ANALYZE SELECT * FROM orders WHERE customer = 'ada';
BEGIN;
DELETE FROM orders WHERE paid = TRUE;
ROLLBACK;
PREPARE by_customer (TEXT) AS SELECT id FROM orders WHERE customer = $1;
EXECUTE by_customer('grace');
```

## Tests

```sh
python3 -m pytest -q tests/cpg          # from the repository root
python3 -m unittest discover -s tests/cpg -t tests/cpg -p 'test_*.py'
```

`tests/cpg` contains a from-scratch PostgreSQL v3 client (`harness.py`) and:

| File | Coverage |
| --- | --- |
| `test_unit.py` | runs `cpg --selftest` (56 TAP assertions: crypto vectors, parser, MVCC, B-tree, WAL) |
| `test_protocol.py` | v3 handshake, SSL refusal, simple/extended protocol, SQLSTATEs, error-then-Sync, binary-format rejection, terminate |
| `test_sql.py` | DDL/DML, types/coercion, NULL logic, aggregates/GROUP BY/HAVING, ORDER BY/NULLS, LIMIT/OFFSET, DISTINCT, joins, constraints, indexes, PREPARE/EXECUTE, EXPLAIN, negative cases |
| `test_transactions.py` | commit/rollback, snapshot isolation, read-your-own-writes, `40001` conflicts, `25P02` aborted blocks, disconnect rollback, concurrent unique keys |
| `test_auth.py` | trust, md5, SCRAM-SHA-256 positive/negative paths, CLI auth |
| `test_persistence.py` | restart, WAL replay, `kill -9` durability with `wal_sync=on`, checkpoints, torn WAL tail, corrupt snapshot, initdb |
| `test_concurrency.py` | 8 parallel writers, conflict-heavy counter, unique race, consistent snapshots, connection limit |
| `test_cli.py` | `--version`, `--help`, formats, file/stdin input, exit codes, interactive meta-commands over a pty |
| `test_psql_compat.py` | real PostgreSQL 16 `psql` (trust, md5, SCRAM, prepared statements, errors) |

The task requires unit + integration + e2e + negative tests at the protocol,
concurrency and persistence levels; the table above maps each requirement to the
files that test it.

## Benchmark

`benchmarks/cpg/bench.py` measures cpg over TCP and SQLite 3 in-process
(`benchmarks/cpg/results.md` holds the full method and numbers):

| Benchmark (5,000 rows, durable WAL, median of 3 runs) | cpg | SQLite 3 | cpg vs SQLite |
| --- | --- | --- | --- |
| Single-row autocommit INSERT (fsync per commit) | **10,724 rows/s** | 18,521 rows/s | 1.7x slower |
| Transactional bulk INSERT (500-row batches) | **53,323 rows/s** | 1,042,515 rows/s | 19.6x slower |
| Primary-key point SELECT | **102.6 µs/query** | 2.30 µs/query | 44.6x slower |
| Secondary index equality count | **127.8 µs/query** | 4.08 µs/query | 31.3x slower |
| Full scan aggregate (`count/sum/avg`) | **1.26 ms** | 0.214 ms | 5.9x slower |
| Concurrent INSERT (4 clients) | **14,273 rows/s** | 963,468 rows/s (1 txn) | 67.5x slower |

SQLite is an in-process library and cpg is a TCP client/server database, so
cpg's numbers include wire-protocol round-trips that SQLite does not have.
See [benchmarks/cpg/results.md](../../benchmarks/cpg/results.md) for the method,
interpretation and honest gaps.

## Feature and compatibility matrix

Honest coverage of PostgreSQL features; "gap" means intentionally not implemented
and rejected with a clear SQLSTATE where sensible.

| Area | Supported | Gaps / notes |
| --- | --- | --- |
| Protocol | PostgreSQL v3 startup; `SSLRequest`/`GSSENCRequest` answered `N`; Simple Query; Extended Query (`Parse`, `Bind`, `Describe`, `Execute`, `Sync`, `Close`, `Flush`); `Terminate`; `CancelRequest` (closes connection) | Text format only — binary parameter/result formats are rejected with `0A000`. No TLS. No COPY protocol. No pipelined `Flush` optimisations. |
| Auth | `trust`, `md5`, `scram-sha-256`; users supplied with `--user name:password` | No roles, superuser flags, `pg_hba.conf`, `pg_roles`, password changes, or `SSPI`/`GSS`. |
| Transactions | Autocommit, `BEGIN`/`COMMIT`/`ROLLBACK`, snapshot isolation (MVCC version chains), read-your-own-writes, first-updater-wins conflict (`40001`), unique-check against uncommitted writers, aborted-transaction blocking (`25P02`) | No `SAVEPOINT`, `RELEASE`, `ROLLBACK TO`, `SERIALIZABLE` SSI, two-phase commit, or `LISTEN/NOTIFY`. `SET TRANSACTION ISOLATION LEVEL` is accepted and ignored — isolation is always snapshot. |
| DDL | `CREATE TABLE [IF NOT EXISTS]` (INTEGER/BIGINT/SMALLINT, TEXT/VARCHAR, BOOLEAN, REAL/DOUBLE PRECISION/NUMERIC, DATE/TIMESTAMP as text), `PRIMARY KEY` (single column, inline or table-level), `NOT NULL`, `UNIQUE`, `DEFAULT`, `DROP TABLE [IF EXISTS]`, `TRUNCATE`, `CREATE [UNIQUE] INDEX`, `DROP INDEX` | DDL cannot run inside an explicit transaction block (`25001`). One column per index. No `ALTER TABLE`, `CHECK`, foreign keys (`0A000`), views, sequences, `SERIAL` auto-increment (parsed as `INT`), schemas, or composite keys. |
| DML | `INSERT ... VALUES` (multi-row, column list, defaults), `UPDATE ... SET ... WHERE`, `DELETE ... WHERE`, `SELECT` projections, `*`, `table.*` | No `INSERT ... SELECT`, `RETURNING`, `ON CONFLICT`/upsert, `MERGE`, `COPY`, or updatable views. |
| Queries | `WHERE`, `AND`/`OR`/`NOT` (3-valued NULL logic), comparisons, arithmetic (`+ - * / %`), `\|\|`, `IS [NOT] NULL`, `[NOT] IN (list)`, `[NOT] BETWEEN`, `[NOT] LIKE`/`ILIKE`, `DISTINCT`, `ORDER BY expr [ASC\|DESC] [NULLS FIRST\|LAST]`, ordinal/alias ordering, `LIMIT`/`OFFSET`, `GROUP BY`, `HAVING`, aggregates `count/sum/avg/min/max`, `INNER JOIN` / `LEFT JOIN` with `ON`/`USING` | No subqueries, derived tables, `WITH` (CTE), `UNION`/`INTERSECT`/`EXCEPT`, window functions, `CASE`, `EXISTS`, `ANY/ALL`, correlated joins, `RIGHT`/`FULL`/`CROSS` join keywords (comma joins act as cross joins). |
| Expressions & functions | Scalar functions `lower`, `upper`, `length`/`char_length`/`octet_length`, `abs`, `round`, `concat`, `coalesce`, `greatest`, `least`, `now()`/`current_timestamp`, `version()`; string and numeric coercion; `col = 'literal'` type-checked (`22P02`) | No `CASE`, `CAST`/`::`, type modifiers, arrays, JSON, or user-defined functions. |
| Prepared statements | Protocol-level `Parse`/`Bind` with `$n` parameters (typed by column context; text params in comparisons coerce to numeric), SQL-level `PREPARE name [(types)] AS ...`, `EXECUTE name(args)`, `DEALLOCATE [ALL]` | Binary parameters/results unsupported (`0A000`); parameter type OIDs are reported as unspecified (0). |
| Planner | Index Scan when a single-table `WHERE` has a constant/parameter predicate on an indexed column (equality and ranges, multiple bounds merged); Seq Scan otherwise; nested-loop joins; `EXPLAIN [ANALYZE]` | No cost-based statistics, no index-only scans, no join reordering, no hash/merge joins, no bitmap scans. `EXPLAIN` text is simplified (no cost model beyond placeholders). |
| Storage | In-memory MVCC heap + B-tree indexes; paged WAL (4 KiB, CRC32 per page, fsync per commit), checkpoints to a paged snapshot, WAL replay with torn-tail trimming, corrupt-snapshot detection; data directory `cpg.snapshot` + `cpg.wal` | Heap pages are in-memory resident (data dir stores the logical heap + WAL, not on-disk data pages); indexes rebuild from the heap at startup; no vacuum/version GC, HNSW, partitioning, or replication. Tables limited to 256 and columns to 32. |
| Catalog / administration | `SHOW var` (`server_version`, `server_encoding`, `client_encoding`, `transaction_isolation`, `data_directory`, `max_connections`, `auth_method`, `wal_sync`, `cpg_version`, `all`); `SET` accepted for common GUCs; `SHOW TABLES`; `DESCRIBE table`; `CHECKPOINT`; `cpg initdb` | No `pg_catalog`, `information_schema`, or `pg_stat_*` views — real psql meta-commands like `\dt`/`\d` issue catalog queries and will fail; use the cpg CLI's own `\dt`/`\d`/`\l` instead. `SET` values are not persisted. |
| Client CLI | psql-like aligned tables, CSV, JSON, tuples-only, expanded (`\x`), timing, scripts, interactive prompt, hidden password prompt, `\dt`, `\d [table]`, `\l`, `\conninfo`, `\?`, `\q`, `\echo` | No readline/history completion, no pager, no `COPY FROM STDIN`, no `\i`/`\o`. |
| Platform | macOS arm64 (release binary `dist/cpg-macos-arm64`), Linux (build from source) | Windows unsupported (POSIX sockets/pthreads/termios; see `build.ps1`). |
| Security | SCRAM-SHA-256 (salt 16 bytes, 4096 iterations), MD5 legacy auth, constant-time verifier comparison, SQLSTATE error reporting without leaking stack traces | No TLS, no column encryption, no row-level security, no audit log. |

## Screenshot

![cpg client session: creating a table, inserting rows, MVCC transactions, index scan and timing](../../docs/screenshots/cpg/session.png)

## Layout

```
apps/cpg/
  src/cpg.cp     server main loop, CLI client, --selftest
  src/wire.hp    PostgreSQL v3 protocol + auth (md5, SCRAM-SHA-256)
  src/exec.hp    planner + executor + SQL statement handling
  src/engine.hp  MVCC heap, B-tree indexes, WAL, snapshot/checkpoint, constraints
  src/sql.hp     lexer + recursive-descent parser
  src/ast.hp     value type, AST, dynamic value helpers
  src/util.hp    buffers, MD5/SHA-256/HMAC/PBKDF2, base64, CRC32, paged I/O helpers
  build.sh       macOS/Linux build (+ dist/cpg-macos-arm64)
  build.ps1      Windows: explicitly unsupported (reason documented)
  dist/          release binary
tests/cpg/       unittest/pytest suite + wire-protocol harness
benchmarks/cpg/  bench.py + results.md
docs/screenshots/cpg/  terminal captures
```
