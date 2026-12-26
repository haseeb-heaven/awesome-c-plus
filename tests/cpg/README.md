# cpg tests

End-to-end, integration, protocol, concurrency and negative tests for the `cpg`
database. Python 3 standard library only (zero network access — everything runs
on loopback against a temporary server), works with `pytest` or `unittest`.

## Run

From the repository root:

```sh
python3 -m pytest -q tests/cpg
# or
python3 -m unittest discover -s tests/cpg -t tests/cpg -p 'test_*.py'
```

`harness.py` builds the release binary through `apps/cpg/build.sh` on first use
(set `CPG_SKIP_BUILD=1` to reuse `apps/cpg/bin/cpg`, e.g. after a debug build).
Pass `single_test.py::Class::test` to pytest to run one case.

## What is covered

| File | Kind | Covers |
| --- | --- | --- |
| `harness.py` | helper | PostgreSQL v3 wire client (startup, MD5 + SCRAM-SHA-256 auth, simple + extended query, parsing of all backend messages) and a server launcher on an ephemeral port |
| `test_protocol.py` | protocol-level | handshake and ParameterStatus, SSLRequest refusal, empty query, multi-statement simple query, error-then-ReadyForQuery, SQLSTATEs, extended Parse/Bind/Describe/Execute/Sync/Close, Describe statement ParameterDescription, error ignored until Sync, binary-format rejection (`0A000`), Close of a missing statement is a no-op, bad protocol version rejected (`0A000`), unknown message type (`08P01`), Terminate |
| `test_sql.py` | integration | DDL/DML, types and coercion, NULL three-valued logic, aggregates + GROUP BY/HAVING, ORDER BY/NULLS/LIMIT/OFFSET, DISTINCT, INNER/LEFT JOIN, expressions and functions, constraints (`23505`, `23502`, `22P02`), unique indexes, PREPARE/EXECUTE/DEALLOCATE, EXPLAIN, SHOW/DESCRIBE/SHOW TABLES, 19 negative SQL cases |
| `test_transactions.py` | integration | COMMIT/ROLLBACK, snapshot isolation across connections, read-your-own-writes, first-updater-wins `40001` on update/delete, aborted transaction blocks (`25P02`), disconnect rollback, DDL in transaction (`25001`), concurrent unique-key conflict |
| `test_auth.py` | integration + negative | trust, MD5 and SCRAM-SHA-256 positive/negative paths, unknown users, special characters, missing `--user` config (exit 2), CLI auth against MD5 and SCRAM servers |
| `test_persistence.py` | e2e | restart survival, WAL replay, `kill -9` durability with `wal_sync=on`, uncommitted writes lost on `kill -9`, explicit CHECKPOINT + WAL, torn WAL tail recovery, corrupt snapshot refusal, DROP/TRUNCATE persistence, `cpg initdb` |
| `test_concurrency.py` | concurrency | 8 parallel writers, conflict-heavy counter with retries, concurrent unique insert race (exactly one winner), consistent reader snapshots during batched writes, 20 idle connections, `--max-connections` limit |
| `test_cli.py` | e2e | `--version`/`--help`/usage exit codes, table/CSV/JSON/tuples-only output, `-c`, `-f`, stdin scripts, SQL error exit code, connection failure, `--timing`, interactive pty session with `\dt`, `\d`, query and `\q` |
| `test_psql_compat.py` | e2e (real client) | PostgreSQL 16 `psql` against cpg: trust, MD5 and SCRAM auth (incl. wrong password), scripts with transactions, prepared statements, error reporting (skipped if `psql` is absent) |
| `test_unit.py` | unit | runs `cpg --selftest`: 56 TAP assertions covering MD5/SHA-256/HMAC/PBKDF2 test vectors, base64, parser errors, SQL round-trips, MVCC visibility, 1000-row B-tree operations and invariant checks, WAL replay, checkpoint + replay |

Every server-based test uses its own temporary data directory and ephemeral port
and terminates the server on teardown.
