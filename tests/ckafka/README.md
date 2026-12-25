# ckafka tests

End-to-end tests for `apps/ckafka`, written with pytest + the standard library.
They build the release binary on first use, start real `ckafka serve` brokers
on ephemeral ports with temporary data directories, and talk to them through
the CLI and a raw TCP client.

```sh
python3 -m pytest tests/ckafka -q      # 30 tests, ~10 s
scripts/test-all.sh ckafka             # repository runner
apps/ckafka/bin/ckafka --selftest      # 51 in-process assertions
```

Zero network beyond 127.0.0.1; no external services or fixtures.

## What is covered

| Area | Tests |
| --- | --- |
| CLI surface | `--help`, `--version`, unknown command, missing arguments, `ping`, `--selftest`, invalid broker address, connection refused |
| Topics | create / list / describe / delete, JSON output, duplicate create, invalid names (`bad/name`, `../escape`), too many partitions, delete of a missing topic |
| Produce and ordering | stdin lines, `--value`, `--count` generation, keys, 250-record ordering, monotonic timestamps, JSONL fields, partition routing by key hash, dense per-partition offsets |
| Offsets and resume | chunked resume by explicit offset with no gaps or duplicates, `earliest`, `latest`, past-the-end, negative/invalid options |
| Consumer groups | two partitions in one group, committed offsets per partition, resume with zero duplicates, replay after reset, numeric reset with metadata, delete group, `groups list/describe`, uncommitted offset = none |
| Segments and indexes | segment rolling by size, 20-digit segment names that equal their first offset, 16-byte index entries pointing at the right record, topic `meta` file |
| Retention | size-based segment deletion, time-based segment expiry, retained bytes bounded by policy, `log_start` advance, fetch below `log_start` rejected, group commit below `log_start` moved forward |
| Durability | broker restart keeps topics, records and committed offsets; torn tail truncated on recovery; index rebuilt; writes continue after recovery; `--fsync` mode |
| Concurrency | a `--follow` consumer receives five interleaved producer batches in order; four parallel producers produce 240 records with unique gap-free offsets |
| Wire protocol | raw-socket framing for PING, CREATE_TOPIC, PRODUCE, FETCH, LIST_OFFSETS, DELETE_TOPIC, group join/heartbeat/commit/fetch/leave/delete; unknown API key returns UNSUPPORTED; truncated payloads return INVALID_REQUEST; oversized and undersized frame headers close the connection without crashing the broker |

## Negative tests

Invalid topic names, duplicate topics, unknown topics/partitions, fetch offsets
below the log start, invalid consumer options (`--offset bogus`, `--format xml`,
missing topic), out-of-range offset resets, unknown groups, and malformed
protocol frames are all asserted to fail with the documented error code or exit
status rather than crash or silently succeed.
