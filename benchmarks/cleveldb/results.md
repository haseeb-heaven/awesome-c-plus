# cleveldb benchmark results

Measured on arm64 / arm (Darwin 27.2.0, Python 3.15.3, SQLite 3.55.0, C+ 0.3.3-alpha).
Workload: 100,000 keys x 100-byte values, 50,000 random point lookups. Date: 2026-12-26.

Reproduce with:

```sh
python3 benchmarks/cleveldb/bench.py --entries 100000 --value-size 100 --gets 50000 --write
```

## 1. In-process engine (cleveldb bench)

One process drives the C+ engine API directly (batches of 1,000, `--no-sync`).

| Measurement | Result |
| --- | --- |
| bulk write (100,000 entries) | 327.7 ms · 305,174 ops/s · 29.1 MB/s |
| random get (50,000 lookups) | 610.6 ms · 81,881 ops/s |
| forward scan | 52.5 ms · 1,905,488 entries/s |
| reverse scan | 68.3 ms · 1,463,058 entries/s |
| reopen | 118.1 ms |
| manual compaction | 115.5 ms |
| get after compaction | 62,739 ops/s |
| WAL bytes written | 12,004,800 |
| SST bytes before / after compaction | 25,751,637 / 11,596,972 |
| memtable flushes / automatic compactions | 14 / 5 |

## 2. Bulk load vs SQLite 3 (CLI process boundaries included)

cleveldb: `import --chunk 1000 --no-sync` then `compact` (two CLI runs, WAL + LSM flushes + leveled compaction). SQLite: one transaction with `executemany` (`journal_mode=OFF`, `synchronous=OFF`) then `VACUUM`.

| Metric | cleveldb | SQLite 3 |
| --- | --- | --- |
| load time | 0.41 s (+ compact 0.32 s) | 0.21 s (+ VACUUM 0.16 s) |
| total time | 0.74 s | 0.37 s |
| throughput | 135,923 entries/s · 13.0 MB/s | 269,841 entries/s · 25.7 MB/s |
| disk footprint | 11,597,528 bytes (116.0 B/key) | 14,376,960 bytes (143.8 B/key) |

cleveldb is **1.99x slower** than sqlite3 on bulk load (import 0.41 s + compact 0.32 s vs insert 0.21 s + VACUUM 0.16 s; throughput ratio 0.50x).

cleveldb persisted counters after the run: flushes=15, compactions=10, compacted read=34,844,628 B, compacted written=34,790,696 B, WAL=12,004,800 B, SST=46,441,600 B, files=6.

## 3. Random point reads vs SQLite 3

cleveldb: one persistent `session` process (open once, then `get` per line). SQLite: one connection, one `SELECT` per key.

| Metric | cleveldb | SQLite 3 |
| --- | --- | --- |
| 50,000 random gets | 1.084 s | 0.530 s |
| throughput | 46,141 ops/s | 94,426 ops/s |
| hits | 50,000 | 50,000 |

cleveldb is **2.05x slower** on random point reads (throughput ratio 0.49x).

## 4. Ordered full scan vs SQLite 3

cleveldb: `scan --keys-only` (one CLI run). SQLite: `SELECT k ORDER BY k`.

| Metric | cleveldb | SQLite 3 |
| --- | --- | --- |
| full ordered scan | 0.097 s | 0.070 s |
| throughput | 1,035,176 rows/s | 1,420,593 rows/s |
| rows | 100,000 | 100,000 |

cleveldb is **1.37x slower** on the ordered full scan (throughput ratio 0.73x).

## Notes and honest gaps

- LevelDB is not installed on this machine (no Homebrew formula present, no `plyvel`), so the measured baseline is SQLite 3, the other embedded engine named in the roadmap. cleveldb's on-disk layout (WAL + labeled SSTables with Bloom filters and level metadata) is LevelDB-style, but no LevelDB numbers are claimed here.
- cleveldb has no block compression (LevelDB ships Snappy by default); SSTables store prefix-compressed keys, CRC32C checksums and a Bloom filter per table. This is the largest remaining space/IO gap versus LevelDB.
- The cleveldb and SQLite runs are not symlinked I/O tiers: cleveldb is a separate process per CLI call with its own fsyncs on manifest updates, and SQLite ran with `journal_mode=OFF` for the bulk load. The in-process engine numbers in section 1 show the C+ engine without process boundaries.
- Single writer per process (no file lock between concurrent processes); point lookups read one data block per SSTable that passes the Bloom filter (no block cache yet).

