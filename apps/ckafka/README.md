# ckafka — single-binary event-streaming system (Kafka subset) in Modern C+

`ckafka` is a self-contained event-streaming broker and client toolkit written
in C+ (safe mode, no `--legacy-c`). One binary plays every role: broker, admin
CLI, producer and consumer. It speaks a compact framed binary protocol over
TCP and stores records in Kafka-style append-only log segments with per-segment
offset indexes, retention by size and age, and consumer groups with committed
offsets.

```text
$ ckafka serve --data ./data --port 9092 &
ckafka broker 0.1.0 listening on 127.0.0.1:9092 data=./data topics=0
$ ckafka topic create orders --partitions 3
created topic orders (partitions=3)
$ printf 'order-1\norder-2\n' | ckafka produce orders --key user-42
produced 2 records to orders[0] offsets 0..1
$ ckafka consume orders --group billing
order-1
order-2
```

![ckafka terminal session: broker, topics, produce, consumer group, offsets, selftest](../../docs/screenshots/ckafka/session.png)

## Why C+

The broker is a single ~3.2k-line `.cp` file built with `c+` in its default
safe mode. C+ adds nullability checking (`[CPLUS-NONNULL]`), bounds and
ownership diagnostics over plain C without changing the ABI, so the program
still talks directly to POSIX sockets, `poll`, `pread`/`write` and `fsync` with
zero runtime dependencies. One ~186 KB standalone binary starts in under 5 ms
and needs no JVM, no ZooKeeper and no configuration files.

## Features

- **Topics with partitions** — create, list, describe, delete; 1–32 partitions
  per topic; key-hash routing (FNV-1a) or explicit partition.
- **Append-only log segments** — `000000000000000000.log` files named by their
  base offset, rolled at a configurable byte threshold. Every record carries a
  CRC-32; a torn or corrupt tail is truncated at startup.
- **Offset indexes** — a `.index` file per segment with one 16-byte entry per
  record (offset, file position). Fetch by offset binary-searches the index,
  crosses segment boundaries and works inside the middle of a segment.
- **Fetch by offset** — `earliest`, `latest` or an explicit offset; offsets
  below the log start return `OFFSET_OUT_OF_RANGE`.
- **Retention** — size-based (`--retention-bytes` per topic) and time-based
  (`--retention-ms`, oldest segments only, never the active segment). Whole
  segments are unlinked and the log start advances; a periodic sweep runs every
  100 ms in the broker loop.
- **Producers and consumers** — CLI clients plus a documented binary protocol
  that the tests exercise with a raw Python socket client.
- **Consumer groups** — join/heartbeat/leave with generation numbers and
  round-robin partition assignment; offset commit/fetch per (group, topic,
  partition) with metadata, persisted to `offsets/commits.log`; offset reset
  (`earliest`, `latest`, number); group list/describe/delete. Members rejoin
  when a rebalance bumps the generation.
- **Durability** — topics, metadata, records, indexes and committed offsets
  survive restarts; optional `--fsync` on every append.
- **Tooling** — `--help`, `--version`, `--selftest` (51 assertions, forks a
  broker on an ephemeral port, no external state), `--json` output on admin
  commands, `--format jsonl` on consume, `--follow` streaming consume.

## Compatibility with Apache Kafka

`ckafka` implements a working subset of Kafka's data model; it is **not** wire
compatible with the Kafka protocol and does not claim to be a Kafka drop-in.

| Capability | ckafka | Apache Kafka | Notes |
| --- | --- | --- | --- |
| Topics, partitions | ✅ | ✅ | 1–32 partitions per topic; 64 topics per broker |
| Append-only log segments | ✅ | ✅ | `.log` + `.index`, segment named by base offset |
| Offset index | ✅ | ✅ | One index entry per record, binary search on fetch |
| Produce / fetch by offset | ✅ | ✅ | Binary protocol over TCP |
| Key-based partition routing | ✅ | ✅ | FNV-1a hash of the key |
| Consumer groups, offset commit/fetch | ✅ | ✅ | Generation-based rebalance, round-robin assignment |
| Offset reset | ✅ | ✅ | `earliest`, `latest`, explicit; via CLI |
| Size + time retention | ✅ | ✅ | Segment-granular, oldest segments first |
| Delete records before an offset | ✅ | ✅ | Segment-granular (`DELETE_RECORDS`) |
| Restart persistence, torn-tail recovery | ✅ | ✅ | CRC-validated scan on startup |
| Multi-node clusters, partition leadership | ❌ | ✅ | Single broker process; no replication, no ISR |
| Replication (`crsync`) | ❌ | ✅ | Optional dependency in the roadmap, not implemented |
| Kafka wire protocol / client compatibility | ❌ | ✅ | Own framing (documented below) |
| Log compaction | ❌ | ✅ | No `compact` cleanup policy |
| Idempotent / transactional producer | ❌ | ✅ | No producer IDs, no atomic multi-record commit |
| Authentication / TLS (SASL, SSL) | ❌ | ✅ | Loopback or trusted networks only |
| ACLs, quotas, throttling | ❌ | ✅ | Not implemented |
| Dynamic group membership / session timeouts | ⚠️ | ✅ | Static membership; heartbeat checks generation, does not evict idle members |
| Multiple topics per consumer group | ❌ | ✅ | A group is bound to one topic |
| Offset retention / expiration | ❌ | ✅ | Committed offsets live until the group is deleted |
| `__consumer_offsets` topic | ❌ | ✅ | Commits live in `offsets/commits.log` |
| Kafka Streams / Connect | ❌ | ✅ | Out of scope |

## Build

Requirements: the C+ compiler (`c+` v0.3.3-alpha) and Python 3 for the tests.

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"   # or scripts/bootstrap-toolchain.sh
cd apps/ckafka
./build.sh --release        # -> bin/ckafka and dist/ckafka-macos-arm64
./build.sh --debug          # -> bin/ckafka (unoptimised)
```

`build.sh` honors `CPLUS=/path/to/c+` and accepts `--release` (default) or
`--debug`; it prints the binary path as the last line.

**Linux.** Same script: `./build.sh --release` writes `dist/ckafka-linux-x86_64`
or `dist/ckafka-linux-arm64` depending on the host.

**Windows.** Not supported natively yet: the broker and clients use POSIX
sockets, `poll(2)`, `unistd.h` and `dirent.h`, which the C+ 0.3.3-alpha Windows
backend does not provide. `build.ps1` explains this and exits non-zero; use WSL2
with the Linux toolchain (`bash build.sh`).

## Usage

Global option for clients: `--broker HOST:PORT` (default `$CKAFKA_BROKER` or
`127.0.0.1:9092`).

### Broker

```sh
ckafka serve --data DIR [--port 9092] [--host 127.0.0.1]
             [--segment-bytes 8388608] [--retention-bytes 1g] [--retention-ms 604800000]
             [--fsync] [--quiet]
```

`--segment-bytes` is the roll threshold for every partition; `--retention-*`
are defaults for topics created without their own values. `SIGINT`/`SIGTERM`
shut the broker down cleanly.

### Topics

```sh
ckafka topic create orders --partitions 3 --retention-bytes 64m --retention-ms 86400000
ckafka topic list [--json]
ckafka topic describe orders [--json]
ckafka topic delete orders
```

### Produce

```sh
# one record per stdin line
printf 'order-1\norder-2\n' | ckafka produce orders
# a single keyed value; keys route by hash when --partition is omitted
ckafka produce orders --key user-42 --value '{"total":19.99}'
# generated load: 1000 values, 128 bytes each, 200 records per request
ckafka produce orders --count 1000 --value-size 128 --batch 200 --json
```

`--partition N` pins the partition; otherwise a key selects one by hash and
unkeyed records go to partition 0. Records are only written to an existing
topic.

### Consume

```sh
ckafka consume orders                                # value-per-line, from earliest
ckafka consume orders --partition 1 --offset 42 --max 10
ckafka consume orders --offset latest --follow --idle-ms 2000
ckafka consume orders --format jsonl                 # offset/timestamp/key/value objects
ckafka consume orders --group billing                # consumer group, commits offsets
ckafka consume orders --group billing --max 5
```

Without `--group` the consumer reads one partition (default 0) from
`earliest`, `latest` or an explicit offset, stops at the current end unless
`--follow` is given, and never commits. With `--group` it joins the group, is
assigned partitions round-robin, resumes from the committed offset (or
`--offset`/earliest when nothing is committed), commits after every fetched
batch and rejoins on `STALE_GENERATION`. Readable output goes to stdout; the
`consumed N records` summary goes to stderr.

### Groups and offsets

```sh
ckafka groups list [--json]
ckafka groups describe billing [--json]
ckafka groups delete billing
ckafka offsets fetch --group billing --topic orders --partition 0
ckafka offsets reset --group billing --topic orders --partition 0 --to earliest
ckafka offsets reset --group billing --topic orders --partition 0 --to 42 --metadata rewind
ckafka ping [--json]
```

## Wire protocol (v1)

All integers are big-endian. A connection carries request/response frames:

```text
request:  [u32 length][u16 api_key][u32 correlation_id][payload]
response: [u32 length][u32 correlation_id][i16 error_code][payload]
```

`length` excludes the 4 length bytes and must be 6 … 2 MiB. Strings are `u16`
length + bytes; byte arrays are `i32` length (`-1` = null) + bytes.

| api | Name | Request payload | Response payload |
| ---: | --- | --- | --- |
| 0 | PRODUCE | topic, partition(i32, -1 = key hash), count(u32), [key bytes, value bytes]* | base_offset(i64), count(u32), partition(i32) |
| 1 | FETCH | topic, partition(i32), offset(i64), max_bytes(i32) | high_watermark(i64), log_start(i64), count(u32), [offset(i64), timestamp(i64), key bytes, value bytes]* |
| 2 | METADATA | topic ("" = all) | server string, count(u32), [name, partitions(i32), retention_bytes(i64), retention_ms(i64), [partition(i32), log_start(i64), high_watermark(i64), segments(i32)]*]* |
| 3 | CREATE_TOPIC | name, partitions(i32), retention_bytes(i64), retention_ms(i64) | name |
| 4 | DELETE_TOPIC | name | — |
| 5 | GROUP_JOIN | group, member_id ("" = assign), topic | member_id, generation(i32), member_count(i32), partition count(u32), partition(i32)* |
| 6 | GROUP_HEARTBEAT | group, member_id, generation(i32) | generation(i32) |
| 7 | GROUP_LEAVE | group, member_id | — |
| 8 | OFFSET_COMMIT | group, topic, partition(i32), offset(i64), metadata | — |
| 9 | OFFSET_FETCH | group, topic, partition(i32) | offset(i64, -1 = none), metadata |
| 10 | LIST_GROUPS | — | count(u32), [group, topic, state, members(i32), generation(i32)]* |
| 11 | DESCRIBE_GROUP | group | group, topic, state, generation(i32), member_count(i32), member*, offset_count(u32), [topic, partition(i32), offset(i64), metadata]* |
| 12 | DELETE_GROUP | group | — |
| 13 | DELETE_RECORDS | topic, partition(i32), offset(i64) | log_start(i64) |
| 14 | LIST_OFFSETS | topic, partition(i32) | log_start(i64), high_watermark(i64), total_bytes(i64), segments(i32) |
| 15 | PING | — | server string, protocol(i32) |

Error codes: `0 NONE`, `1 UNKNOWN_TOPIC`, `2 UNKNOWN_PARTITION`,
`3 INVALID_REQUEST`, `4 OFFSET_OUT_OF_RANGE`, `5 TOPIC_EXISTS`,
`6 INVALID_TOPIC`, `7 GROUP_NOT_FOUND`, `8 STALE_GENERATION`,
`9 UNSUPPORTED`, `10 MESSAGE_TOO_LARGE`, `11 INTERNAL`, `12 GROUP_FULL`,
`13 TOPIC_MISMATCH`.

## On-disk layout

```text
<data>/
  topics/<topic>/meta                  partitions, retention_bytes, retention_ms, created_ms
  topics/<topic>/<partition>/000000000000000000.log     record log (segment base = first offset)
  topics/<topic>/<partition>/000000000000000000.index   16 B per record: i64 offset, u64 position
  offsets/commits.log                  append-only: group<TAB>topic<TAB>partition<TAB>offset<TAB>metadata
```

Record in a `.log` segment (all big-endian):

```text
[u32 length][i64 offset][i64 timestamp_ms][u32 crc32][i32 key_len (-1 = null)][i32 value_len][key][value]
```

`length` counts the bytes after itself; `crc32` covers `offset` through the end
of the value. On startup the active segment is scanned and validated; a partial
or corrupt tail is truncated so appends resume from the last valid record.

```mermaid
flowchart LR
  P[producer CLI] -- PRODUCE --> B[broker loop<br/>poll over TCP]
  B --> L[partition log<br/>append + CRC32 + index]
  L --> S1[segment N.log / N.index]
  L --> S2[segment N.log / N.index]
  B -- FETCH --> C[consumer CLI]
  C -- OFFSET_COMMIT --> O[offsets/commits.log]
  B -- retention sweep 100 ms --> S1
```

## Limits

- 64 topics, 32 partitions per topic, 512 segments per partition, 128 groups,
  32 members per group, 16,384 committed offsets, 32 concurrent connections.
- Record limits: key 64 KiB, value 1 MiB, frame 2 MiB.
- Single broker process with a single-threaded `poll` loop: one writer, no
  replication, no cluster membership.

## Tests

```sh
python3 -m pytest tests/ckafka -q            # 30 tests, ~10 s
apps/ckafka/bin/ckafka --selftest            # 51 in-process assertions
scripts/test-all.sh ckafka                   # via the repository runner
```

See [tests/ckafka/README.md](../../tests/ckafka/README.md) for what each test
covers.

## Benchmark

Measured with `python3 benchmarks/ckafka/bench.py` (Apple M2, macOS arm64,
C+ 0.3.3-alpha release build; machine load ~117 during the reported run).

| Metric | Result |
| --- | ---: |
| Produce, batched CLI (100k × 256 B) | 2.218 s — **45,086 msg/s**, 11.0 MiB/s |
| Consume, CLI | 1.193 s — **83,827 msg/s**, 20.5 MiB/s |
| Consume through a consumer group | 3.920 s — 25,508 msg/s |
| Produce latency (one record) | p50 40 µs / p95 161 µs / p99 442 µs |
| Fetch latency (one record) | p50 83 µs / p95 3,893 µs / p99 11,769 µs |
| Raw file append of the same payload | 1,611,661 msg/s (baseline) |

Full numbers, run-to-run spread and methodology: [benchmarks/ckafka/results.md](../../benchmarks/ckafka/results.md).
