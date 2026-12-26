# cleveldb tests

End-to-end tests for the C+ LSM-tree key-value database `cleveldb`.

```sh
python3 -m pytest tests/cleveldb -q
# or without pytest:
python3 -m unittest discover -s tests/cleveldb -p 'test_*.py' -v
# from the repository root through the shared runner:
scripts/test-all.sh cleveldb
```

`test_cleveldb.py` builds `apps/cleveldb/bin/cleveldb` through
`apps/cleveldb/build.sh` when the binary is missing or older than its sources,
then runs the real CLI against temporary databases. It is zero-network and
self-cleaning.

Coverage map:

| Class | What it proves |
| --- | --- |
| `TestCliSurface` | `--help`, `--version`, `--selftest`, usage errors, unknown commands/options, rejected option values |
| `TestBasicKv` | `init` / `put` / `get` / overwrite / `del`, exit codes (0/2/3), raw output, large + unicode values, empty values, missing-database and duplicate-`init` negatives |
| `TestBatchAndExport` | atomic batch (stdin + file), escape decoding, comments, invalid batch applies nothing, export/import roundtrip, chunked import |
| `TestScan` | forward/reverse ordering, `--from`/`--to`/`--limit`, JSON output with escaping, raw `dump` of internal versions |
| `TestOrderingProperty` | randomized put/delete traces checked against a Python dict (multiple seeds), before and after compaction; ordering across flushes |
| `TestCompaction` | flushes + automatic leveled compaction, manual `compact` layout, tombstone dropping, data intact, `verify` clean |
| `TestRecovery` | WAL replay of unflushed writes, torn WAL tail truncation, fragmented records, `SIGKILL` during a session keeps acknowledged puts, corrupt WAL record, corrupt SST block, corrupt manifest, orphan file cleanup |
| `TestSnapshots` | session snapshots across overwrite + flush + compact, snapshot scans, session error handling, `--snapshot` reads |
| `TestVerifyAndDestroy` | `verify` text + JSON, `destroy` confirmation gate and safety checks, `stats` fields |
| `TestBenchCommand` | built-in `bench --json` sanity, `--keep`, refusal to reuse an existing directory |

Negative tests assert the exit codes (2 usage, 3 key not found, 4 corruption)
and that damaged data is reported rather than silently returned.
