# cpg benchmark results

Measured on this Apple Silicon MacBook Pro (arm64, macOS) with the **release**
build of `cpg` (`apps/cpg/dist/cpg-macos-arm64`), C+ 0.3.3-alpha, 5,000-row
table, **durable WAL (`--wal-sync on`, fsync per commit)**.

Reproduce:

```sh
python3 benchmarks/cpg/bench.py --rows 5000
```

Method:

- **cpg** is driven over a real loopback TCP connection speaking the
  PostgreSQL v3 wire protocol (the same Python client used by the tests).
- **SQLite 3** is the baseline: Python's built-in `sqlite3` module, in-process
  (no network), `journal_mode=WAL`, `synchronous=FULL`. It is a library; cpg is
  a client/server database, so network round-trips and text protocol encoding
  are included in cpg's numbers and absent from SQLite's. The comparison is
  therefore about end-to-end usefulness, not an apples-to-apples engine contest.
- Numbers below are **medians of 3 runs** (single runs are noisy because APFS
  fsync latency varies). `bench.py` prints a single run.

| Benchmark | cpg (median of 3) | SQLite 3 (median of 3) | cpg vs SQLite |
| --- | --- | --- | --- |
| Single-row autocommit INSERT (fsync per commit) | **10,724 rows/s** (0.09 ms/row) | 18,521 rows/s (0.05 ms/row) | **1.7x slower** |
| Transactional bulk INSERT (500-row batches in one txn) | **53,323 rows/s** | 1,042,515 rows/s | **19.6x slower** |
| Primary-key point SELECT (round-trip each) | **102.6 µs/query** | 2.30 µs/query | **44.6x slower** |
| Secondary index equality `count(*)` | **127.8 µs/query** | 4.08 µs/query | **31.3x slower** |
| Full scan aggregate (`count/sum/avg` over 5,000 rows) | **1.26 ms** | 0.214 ms | **5.9x slower** |
| Concurrent INSERT (4 clients, 1,000 rows total) | **14,273 rows/s** | 963,468 rows/s (single process, one txn) | **67.5x slower** |
| On-disk size after 5,000 rows + CHECKPOINT | 332 KiB | 228 KiB | 1.46x larger |

## What the numbers say

- **Correctness over speed:** the point-select and secondary-index numbers are
  dominated by one TCP round-trip plus text wire encoding per query (~100 µs on
  loopback, of which the B-tree lookup itself is microseconds). SQLite in this
  benchmark has no round trip at all, so a 30–45x gap is expected for a
  network database against an in-process library.
- **Durability is real:** single-row autocommit inserts fsync the WAL page on
  every commit and still reach ~10k rows/s. Bulk transaction throughput is about
  5x higher than autocommit, as expected once fsyncs are amortised per
  transaction rather than per statement.
- **Full scans are closest:** a 5,000-row aggregate scan takes 1.26 ms end to
  end (~4M rows/s scanned in the executor); here the gap is only ~6x because the
  TCP overhead is amortised over the whole table.
- **Concurrency:** four clients inserting concurrently reach ~14k rows/s, about
  1.4x the single-client autocommit rate — statements serialise on the engine
  mutex, so parallel clients do not yet scale throughput linearly.
- **Honest gaps:** cpg is far behind SQLite in raw throughput and latency. It is
  a PostgreSQL-wire-protocol server with MVCC snapshot isolation, B-tree
  indexes, WAL durability and SCRAM/MD5 auth built in Modern C+ — the value is
  protocol compatibility, correctness under concurrency and crash safety, not
  beating a 25-year-old embedded engine.
