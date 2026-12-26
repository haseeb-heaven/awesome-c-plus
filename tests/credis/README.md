# credis tests

End-to-end tests for the credis server. Every test starts a real `credis`
process on an ephemeral port (with a throwaway data directory) and talks to it
over TCP with a small RESP client (`resp.py`). No mocks, no network beyond
loopback.

## Run

```bash
# from the repository root
python3 -m pytest tests/credis -v
# or, through the repo runner
scripts/test-all.sh credis
```

The tests build `apps/credis/bin/credis` on first use if it is missing.

`redis-cli` / `redis-server` (Homebrew `redis`) are optional: when present,
`test_redis_cli.py` also drives the official client against credis and runs a
differential conformance suite that sends the same command stream to credis and
to a real redis-server and compares every reply. Those two test classes skip
automatically when the Redis tools are not installed.

## Files

| File | What it covers |
| --- | --- |
| `resp.py` | RESP2/RESP3 test client, server fixture, optional reference redis-server |
| `test_protocol.py` | RESP framing, inline commands, pipelining, binary safety, RESP3 (`HELLO 3`), protocol-error / negative tests |
| `test_strings_keys.py` | `SET`/`GET` options, `INCR` family, `APPEND`/ranges/bits, `DEL`/`EXISTS`/`TYPE`/`KEYS`/`RENAME`/`COPY`, wrong-type errors |
| `test_collections.py` | lists, hashes, sets, sorted sets (ranges, options, pops, algebra), negative cases |
| `test_expiry.py` | `EXPIRE`/`TTL` families, `NX|XX|GT|LT`, lazy + active expiry, `SCAN`/`HSCAN`/`SSCAN`/`ZSCAN`, `SELECT`/`FLUSH*` |
| `test_pubsub_multi.py` | `SUBSCRIBE`/`PSUBSCRIBE`/`PUBLISH`/`PUBSUB`, subscribed-mode restrictions, `MULTI`/`EXEC`/`DISCARD`/`WATCH` |
| `test_persistence.py` | snapshot (`SAVE`/`BGSAVE`/`SHUTDOWN`) across restart, AOF replay, `BGREWRITEAOF`, corrupted/truncated snapshot rejection |
| `test_server.py` | `INFO`, `CONFIG`, `CLIENT`, `COMMAND`, `MEMORY`, `MONITOR`, `RESET`, `AUTH`/`requirepass`, `HELLO AUTH` |
| `test_cli.py` | `--help`, `--version`, `--selftest`, exit codes and error messages for bad flags |
| `test_redis_cli.py` | official `redis-cli` smoke tests + differential conformance against `redis-server` |

## Coverage summary

- **Unit-level checks** run inside the binary: `credis --selftest` (33 checks of
  buffers, hashing, glob matching, CRC32, deque, sorted set, RESP parser,
  command execution, snapshot and AOF round-trips).
- **Integration**: every command family through a live socket, including
  negative cases (wrong type, wrong arity, bad numbers, expired keys).
- **End-to-end**: restart with snapshot and AOF, `SHUTDOWN`, corruption
  handling, pub/sub between two clients, WATCH conflict between two clients.
- **Conformance**: differential suites against a real redis-server for strings,
  lists, hashes, sets, sorted sets, keyspace, transactions, expiry and errors.
