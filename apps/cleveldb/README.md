# cleveldb — an embedded LSM-tree ordered key-value database in Modern C+

`cleveldb` is a LevelDB-style embedded database for byte-string keys and values,
written in **Modern C+** (default safe mode, no `--legacy-c`). It ships a
write-ahead log, a skip-list memtable, Bloom-filtered SSTables with prefix
compression and per-block CRC32C checksums, leveled compaction, forward and
reverse iterators, snapshots, atomic write batches and crash recovery — behind
one self-contained CLI binary with no third-party libraries.

![cleveldb terminal session: put, batch, scan, compact, verify](../../docs/screenshots/cleveldb/session.png)

## Why C+

The engine is a set of small byte-level state machines over files: varints,
72-byte log headers, 4 KiB blocks, footer parsing and a 48-byte fixed footer.
C+ keeps that layout-level control while the default safe mode checks pointer
nullability, buffer ownership and integer bounds. Every C+ allocation follows
the ownership rules (`CPLUS_NULLABLE`, checked `realloc`, one release per
owner), and the release build is produced by `c+ build --release` in default
mode (no `--legacy-c`).

## Features

| Area | What is implemented |
| --- | --- |
| Data model | ordered key-value store over arbitrary byte keys and values (`Put`, `Get`, `Delete`, atomic `Batch`) |
| Write-ahead log | append-only records: `crc32c(type+payload)`, length, fragment type; records > 32 KiB are split into FIRST/MIDDLE/LAST fragments; torn tails are detected and truncated |
| Memtable | skip list (max height 12, branching 4) ordered by internal key; flushes to a new L0 SSTable when it reaches `--write-buffer` (default 1 MiB) |
| SSTables | ~4 KiB prefix-compressed data blocks with restart points every 16 keys, per-table Bloom filter (10 bits/key, k = 6, power-of-two bit array, double hashing), block index, 48-byte footer (`CLDBIDX1`), CRC32C on every block and on the index |
| Levels | 7 levels (L0…L6); periodic compaction merges L0→L1 and Ln→Ln+1 by size score (`--base-level` ×10 per level); manual `compact` merges everything into fresh L1 files |
| Internal key ordering | user key ascending, sequence descending; each entry carries `seq << 8 | kind` (`PUT` = 1, `DELETE` = 0) |
| Iterators | merge iterator over memtable + all SSTables; deduplicated user iterator with forward and reverse direction; range bounds, `--from`/`--to`/`--limit`; snapshot-aware visibility |
| Snapshots | sequence-number snapshots; session snapshots are protected from compaction (old versions retained until released); `--snapshot N` reads work while versions are retained |
| MANIFEST / CURRENT | binary manifest with CRC32C listing live files per level, next file number, log number, last sequence and persisted counters; written via temp file + `fsync` + `rename`; `CURRENT` points at the active manifest |
| Crash recovery | WAL replay on open, corrupt/torn tail truncation with a report, obsolete file cleanup (orphan SSTables, old logs and manifests) |
| Metrics | persisted counters (flushes, compactions, compacted bytes read/written, WAL bytes, SST bytes) + runtime counters (puts, gets, hits, bloom checks/hits/misses, memtable hits, SST lookups, compaction bytes, snapshot reads, recovered corruptions, scans) |
| Integrity | `verify` checks every block CRC, index CRC, per-table ordering, entry counts, smallest/largest bounds, Bloom-filter consistency (no false negatives), level overlap and WAL framing; corruption is reported with exit code 4 instead of returning bad data |
| CLI | `init put get del batch import export scan flush compact stats verify dump session bench destroy`, `--help`, `--version`, `--selftest` |

### Compatibility matrix

Honest coverage against a classic LevelDB feature list:

| Feature | cleveldb | Notes |
| --- | --- | --- |
| Put / Get / Delete | ✅ | byte strings; missing keys exit 3 |
| Atomic WriteBatch | ✅ | one WAL record; a `batch` file is all-or-nothing |
| Snapshots | ✅ | in-process (`session` + snapshot retention through compaction); CLI `--snapshot N` is best-effort only while versions are retained |
| Forward + reverse iteration | ✅ | merge iterator; reverse is also tested in property tests |
| Bloom filter | ✅ | 10 bits/key default, `--bloom-bits`, `--no-bloom` |
| Prefix-compressed blocks + restart points | ✅ | restart interval 16 |
| Leveled compaction | ✅ | size-based score; manual full compaction |
| WAL crash recovery / torn-tail truncation | ✅ | tested by `SIGKILL`, garbage tails and flipped bytes |
| Corruption detection (CRC32C) | ✅ | blocks, index, manifest, WAL records |
| Metrics | ✅ | persisted + runtime counters (`stats`, `stats --json`) |
| MANIFEST atomicity | ✅ | temp + fsync + rename; orphan files removed on open |
| Snappy block compression | ❌ | gap: SSTables are uncompressed (only prefix-compressed keys); the main size/IO gap vs LevelDB |
| Block cache | ❌ | gap: each lookup reads its data block through `pread`; index + filter stay in memory per open table |
| Range delete | ❌ | gap |
| User-defined key comparators | ❌ | gap: bytewise ordering only |
| File locking between processes | ❌ | gap: one writer per process, assumed by convention (no `LOCK` file); concurrent writers can corrupt a database |
| Iterator refresh on newer snapshots | ❌ | gap: an open iterator keeps its own view |
| Repair tool | ❌ | gap: `verify` reports; there is no `repair` command |
| Windows build | ❌ | gap: C+ 0.3.3-alpha has no Windows compiler asset; `build.ps1` explains this and exits non-zero |
| LevelDB on-disk format compatibility | ❌ | not compatible (different footer magic, manifest format and bloom layout) |

## On-disk layout

```text
<db>/
  CURRENT                name of the active manifest (MANIFEST-0000NN)
  MANIFEST-NNNNNN        live SSTables per level, next file number, log number,
                         last sequence, persisted counters; magic "CLDBMAN1" + CRC32C
  NNNNNN.log             write-ahead log: records of [u32 crc][u32 len][u8 type][payload]
  NNNNNN.sst             SSTable: data blocks | bloom filter | index block | footer
```

* **WAL record payload** = one encoded batch: `u64 first_seq`, `u32 count`, then
  `u8 kind`, `u32 key_len`, `u32 val_len`, key, value per operation.
* **SSTable data block** = entries `varint shared, varint non_shared, varint
  val_len, key delta, value`, then `u32 restart offsets[]`, `u32 num_restarts`.
* **Index block** = one entry per data block: last key → `u64 offset, u32 size,
  u32 crc32c`.
* **Bloom filter block** = `u8 k` followed by a power-of-two bit array.
* **Footer (48 bytes)** = filter offset/size, index offset/size, index CRC32C,
  reserved, magic `CLDBIDX1`.

## Build

```sh
# macOS / Linux (C+ 0.3.3-alpha on PATH or at ~/.capy/work/cplus-sdk/bin/c+)
cd apps/cleveldb
./build.sh                 # release: bin/cleveldb + dist/cleveldb-macos-arm64
./build.sh --debug         # debug build with the compiler's default sanitizers

# from the repository root
scripts/build-all.sh cleveldb
```

Windows: the C+ 0.3.3-alpha SDK has no Windows compiler asset, so `build.ps1`
prints the reason and exits non-zero instead of pretending to build. The CLI
sources only use POSIX file APIs (`open/pread/pwrite/fsync/rename`), so a
Windows port needs a small shim once `c+` itself runs on Windows.

A prebuilt macOS arm64 binary is committed at
`apps/cleveldb/dist/cleveldb-macos-arm64` (release build, `--sanitize=none`).

## Usage

```sh
cleveldb init ./db                          # create a database
cleveldb put  ./db greeting "hello"         # put / overwrite
cleveldb get  ./db greeting                 # print value (exit 3 if missing)
cleveldb get  ./db greeting --raw           # no trailing newline
cleveldb del  ./db greeting                 # delete (alias: delete)

cleveldb batch  ./db ops.txt                # one atomic batch (file or - for stdin)
cleveldb import ./db big.txt --chunk 2000   # chunked batches for bulk loading
cleveldb export ./db > dump.txt             # live entries as put lines

cleveldb scan ./db                          # key<TAB>value lines, key order
cleveldb scan ./db --from k0050 --to k0060 --limit 5 --reverse
cleveldb scan ./db --keys-only --json --snapshot 42

cleveldb flush  ./db                        # memtable -> new L0 SSTable
cleveldb compact ./db --verbose             # merge all levels into fresh L1 files
cleveldb stats  ./db [--json]               # layout + persisted + runtime metrics
cleveldb verify ./db [--json]               # CRC / ordering / bloom / WAL checks
cleveldb dump   ./db                        # raw internal entries (every version)
cleveldb session ./db                       # scripted or interactive session
cleveldb bench  ./newdir --entries 100000   # in-process benchmark
cleveldb destroy ./db --yes                 # delete a database directory
cleveldb --selftest                         # built-in 34-check engine test suite
```

Batch / export line format (`put`/`del` lines, `#` comments; spaces and control
bytes are escaped as `\x20`, `\n`, `\r`, `\t`, `\\`):

```text
put key\x20with\x20space value\nwith\nnewlines
put tabkey a\tb
del old-key
```

`session` commands read one per line from stdin and flush each reply:

| Command | Reply |
| --- | --- |
| `put <key> <value>` / `del <key>` | `OK` |
| `get <key> [--snapshot=N]` | the value, or `NOT_FOUND` |
| `scan [--from=K] [--to=K] [--limit=N] [--reverse] [--snapshot=N] [--keys-only] [--json]` | entry lines |
| `snapshot` | `snapshot <seq>` (retained through compaction until `release`) |
| `release <seq\|all>` / `flush` / `compact` / `stats` | `OK` / summary |
| `quit` / `exit` | ends the session |

Exit codes: `0` ok · `1` error · `2` usage · `3` key not found · `4` corruption.

## Tests

```sh
python3 -m pytest tests/cleveldb -q
# or: python3 -m unittest discover -s tests/cleveldb -p 'test_*.py' -v
# or: scripts/test-all.sh cleveldb
```

49 end-to-end tests (all passing on this Mac) plus the built-in `--selftest`
(34 checks). Highlights:

* **Ordering property tests** — randomized put/delete traces across multiple
  seeds match a Python dict after every batch and after compaction; forward
  scan is strictly ascending, reverse scan is the exact reverse.
* **Crash recovery** — `SIGKILL` during a `session` keeps every acknowledged
  put; `--no-flush` writes recover from the WAL; appended garbage bytes are
  detected and truncated; a flipped WAL byte stops replay and `verify` flags it.
* **Compaction** — small write buffers force flushes and automatic leveled
  compaction (`stats` proves `flushes > 2`, `compactions > 0`); manual compact
  leaves L0 empty, keeps every key, and drops tombstones on the bottom level.
* **Negative tests** — corrupt SST block → exit 4 (never silent junk), corrupt
  manifest → exit 4, invalid batch lines apply nothing, bad options → exit 2,
  missing keys → exit 3, missing database → exit 1, `destroy` needs `--yes`.
* Details and the coverage map: [tests/cleveldb/README.md](../../tests/cleveldb/README.md).

## Benchmark

`python3 benchmarks/cleveldb/bench.py --write` — 100,000 keys × 100-byte values,
50,000 random point lookups, measured on this Apple Silicon MacBook Pro
(macOS arm64, SQLite 3.55.0, C+ 0.3.3-alpha release build). Full method and
notes: [benchmarks/cleveldb/results.md](../../benchmarks/cleveldb/results.md).

| Workload | cleveldb | SQLite 3 baseline | Comparison |
| --- | ---: | ---: | --- |
| In-process bulk write (100k, batches of 1,000) | 327.7 ms · 305,174 ops/s · 29.1 MB/s | — | — |
| In-process random get (50k) | 610.6 ms · 81,881 ops/s | — | — |
| In-process forward scan | 1,905,488 entries/s | — | — |
| In-process reverse scan | 1,463,058 entries/s | — | — |
| Bulk load (CLI import + compact) | 0.74 s · 135,923 entries/s | 0.37 s · 269,841 entries/s | **1.99x slower** |
| Random point reads (one session process) | 46,141 ops/s | 94,426 ops/s | **2.05x slower** |
| Full ordered scan (`scan --keys-only`) | 1,035,176 rows/s | 1,420,593 rows/s | **1.37x slower** |
| Disk footprint after compaction | 11,597,528 B (116.0 B/key) | 14,376,960 B (143.8 B/key) | 1.24x smaller |

LevelDB is not installed on this machine, so the measured baseline is SQLite 3
(the other embedded engine named in the roadmap); no LevelDB numbers are
claimed. cleveldb's disk footprint is smaller than SQLite's here, while its
throughput is slower than SQLite in every workload above; the main reason is
that every lookup reads an uncached block with `pread` and the engine has no
block compression.

![cleveldb in-process benchmark and snapshot isolation](../../docs/screenshots/cleveldb/bench.png)

## Screenshots

* `docs/screenshots/cleveldb/session.png` — real CLI session: init, put, get,
  atomic batch, scan, compact, stats and verify.
* `docs/screenshots/cleveldb/bench.png` — `cleveldb bench` run plus a snapshot
  session showing an isolated read (`--snapshot=2` returns `1` while the latest
  value is `99`).

Regenerate them with `bash apps/tools/shots-cleveldb.sh` (uses
`apps/tools/termshot.m` to render captured stdout).

## Layout

```text
apps/cleveldb/
  src/cldb.util.hp       CRC32C, varints, buffers, internal keys, batch encoding, escaping
  src/cldb.skiplist.hp   skip-list memtable + iterator + batch application
  src/cldb.wal.hp        fragmented, checksummed write-ahead log writer/reader
  src/cldb.sst.hp        bloom filter, block builder/iterator, SSTable builder/reader
  src/cldb.db.hp         MANIFEST/CURRENT, version set, merge/user iterators,
                         flush, leveled compaction, WAL recovery, snapshots, metrics
  src/cldb.main.cp       CLI commands, session, verify, bench, --selftest
  build.sh, build.ps1, run.sh, README.md
  bin/cleveldb           built binary (git-ignored)
  dist/cleveldb-macos-arm64   release binary
tests/cleveldb/test_cleveldb.py, README.md
benchmarks/cleveldb/bench.py, results.md
docs/screenshots/cleveldb/session.png, bench.png
apps/tools/shots-cleveldb.sh
```

Design choices (pragmatic, within scope): single-threaded engine (no background
compaction thread — compaction runs synchronously after writes and on open);
manifest rewritten in full on flush/compaction (atomic rename); notifications
and status propagation are return codes; `snapshot` retention is tracked for
in-process sessions only.

## Tests + selftest commands

```sh
./apps/cleveldb/bin/cleveldb --selftest
python3 -m pytest tests/cleveldb -q
python3 benchmarks/cleveldb/bench.py --entries 100000 --value-size 100 --gets 50000
```
