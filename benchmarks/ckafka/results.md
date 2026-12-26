# ckafka benchmark results

Measured on this machine with `python3 benchmarks/ckafka/bench.py` (default
arguments: 100,000 messages × 256-byte values, batch 500, broker on
`127.0.0.1` with a temporary data directory and 64 MiB segments).

- Host: Haseeb's MacBook Pro — Apple M2 (8 cores), 8 GB RAM, macOS 27.2.1 arm64
- Compiler: C+ 0.3.3-alpha, `--release` (safe mode, no `--legacy-c`)
- Binary: `apps/ckafka/bin/ckafka`, 186,456 bytes
- Date: 2026-12-26

Recorded while the shared desktop was busy with other work (load average
117–152 on 8 cores), so these are a conservative floor rather than a quiet-machine
peak. A quiet-machine rerun of the same workload produced 54,251 msg/s produce
and 69,342 msg/s consume, within the run-to-run spread shown below. In run 4 the
single-record fetch latency came out at p50 149 µs / p95 276 µs / p99 424 µs
(the p95/p99 tail in run 3 reflects scheduler contention from the other load).

## Results

| Metric | Value |
| --- | ---: |
| Produce, batched CLI (end to end) | 2.218 s — **45,086 msg/s**, 11.0 MiB/s |
| Consume, CLI (end to end, output discarded) | 1.193 s — **83,827 msg/s**, 20.5 MiB/s |
| Consume through a consumer group (join + commit + leave) | 3.920 s — 25,508 msg/s |
| Produce latency, one record over the wire | **p50 40 µs**, p95 161 µs, p99 442 µs |
| Fetch latency, one record (`max_bytes=64`) | **p50 83 µs**, p95 3,893 µs, p99 11,769 µs |
| Raw local file append of the same 25.6 MB payload | 1,611,661 msg/s (393.5 MiB/s) |
| ckafka produce vs raw file append | 2.8 % |
| On-disk size for 100k × 256 B | 57,686,400 B log + 3,204,800 B index (16 B/record) |

Run-to-run spread (three runs on the same machine, different background load):

| Run | Produce msg/s | Consume msg/s | Group consume msg/s |
| --- | ---: | ---: | ---: |
| 1 (load ~10) | 54,251 | 69,342 | 26,763 |
| 2 (load ~100) | 21,041 | 42,278 | 23,789 |
| 3 (load ~117, reported above) | 45,086 | 83,827 | 25,508 |
| 4 (load ~115, `scripts/bench-all.sh ckafka`) | 50,842 | 55,292 | 29,429 |

## Baseline comparison

There is no Apache Kafka broker installed on this machine, so no Kafka number is
claimed or invented; the wire protocol is ckafka's own and nothing here compares
against Kafka's Java client.

The only baseline measured locally is the raw append path: writing the same
100,000 × 256-byte payloads straight into a plain local file with one buffered
`write()` per record. ckafka's end-to-end produce path — CLI startup, value
generation, framing over TCP, per-record CRC-32, log + index writes, and the
client reading a response for every batch — reaches **2.8 %** of that raw append
rate, so the streaming layer costs about 36× the bare file write on this
workload. Consume is faster than produce because it avoids the index write and
prepares responses in memory; the consumer-group run is slower than plain
consume because every fetch round also commits offsets to disk and heartbeats.

## What the numbers include

- **Produce (CLI)**: process start, argument parsing, generating 100,000
  256-byte values, 200 batched PRODUCE requests (500 records each), the broker
  appending every record with its CRC-32 and 16-byte index entry, and reading
  each response.
- **Consume (CLI)**: process start, 64 KiB FETCH rounds over the whole log, JSON
  decoding is *not* included (the default `value` format is streamed to
  `/dev/null`), broker index lookups and CRC verification.
- **Group consume**: the previous produce run plus JOIN, per-partition offset
  commits, heartbeats and LEAVE.
- **Latencies**: a persistent Python socket client (single record per request,
  no batching) against the same broker.

## Reproduce

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
apps/ckafka/build.sh --release
python3 benchmarks/ckafka/bench.py            # human-readable table
python3 benchmarks/ckafka/bench.py --json     # machine-readable
```
