# crsync benchmark results

Measured with `python3 benchmarks/crsync/bench.py --runs 3` on
**Apple M2 MacBook Pro (8 cores, 8 GB RAM), macOS arm64**, files in a fresh
temporary directory on the internal SSD.

- crsync: `crsync 1.0.0` (`--release`, C+ 0.3.3-alpha, default safe mode)
- baseline: `/usr/bin/rsync` — `openrsync: protocol version 29`
- Each row is the median of 3 timed runs after preparing the files outside the
  timer; the destination is verified byte-for-byte after every run.
- Raw data: [`results.json`](results.json). Reproduce with:

```sh
apps/crsync/build.sh
python3 benchmarks/crsync/bench.py --runs 3
```

## Large file: 64 MiB single file

| Workload | Tool | Median | Bytes sent | Literal bytes | Matched bytes |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 MiB, 64-byte in-place mutation | **crsync** | 4501.7 ms | **65,652** | 65,536 | 67,043,328 |
| 64 MiB, 64-byte in-place mutation | rsync | 885.5 ms | 67,117,211 | 67,108,864 | 0 |
| 64 MiB, 64 KiB inserted at front | **crsync** | 8000.1 ms | **131,175** | 131,072 | 67,043,328 |
| 64 MiB, 64 KiB inserted at front | rsync | 1722.3 ms | 67,182,755 | 67,174,400 | 0 |
| 64 MiB, unchanged (no-op rescan) | **crsync** | **8.8 ms** | 40 | 0 | 0 |
| 64 MiB, unchanged (no-op rescan) | rsync | 40.8 ms | 113 | 0 | 0 |
| 64 MiB, first full sync | **crsync** | 6462.5 ms | 67,110,229 | 67,108,864 | 0 |
| 64 MiB, first full sync | rsync | 2746.9 ms | 67,117,217 | 67,108,864 | 0 |

Reading the table:

- **Delta size**: a 64-byte edit costs 65.6 KB on the wire (0.1% of the file,
  one 64 KiB block + protocol frames); a 64 KiB insertion at the front costs
  131 KB because two blocks are resent while the remaining 1,023 blocks are
  copied from the destination. This is the headline result of the delta engine.
- **Wall time**: crsync is **slower** than openrsync on every workload that
  moves data: 5.1x slower for the mutation, 4.6x slower for the insertion,
  2.4x slower for the first full sync. The time goes to the SHA-256 signature
  pass (64 MiB hashed by both sides), the rolling scan, whole-file verification
  and the C+ safe-mode checks. It is 4.6x **faster** on the no-op rescan, which
  is just a metadata walk.
- openrsync in this environment sent the whole file for both delta workloads
  (its `Matched data` is 0), so the two tools do not do the same amount of
  hashing: the byte column compares crsync's delta engine against a full
  resend.

## Many small files: 300 files in 12 directories (~1.1 MB)

| Workload | crsync | rsync | Ratio |
| --- | ---: | ---: | --- |
| Fresh sync into empty destination | **552.0 ms** | 625.4 ms | 1.13x faster |
| No-op rescan | **114.0 ms** | 160.2 ms | 1.41x faster |
| One file changed | 313.4 ms | 51.7 ms | **6.1x slower** |

Small-file trees are dominated by per-file protocol round trips (open, stat,
signature, ack). The fresh sync and rescan are slightly faster than openrsync;
a single changed file is slower because crsync still computes a full signature
for the changed file and rewrites it through a temp file.

## Method notes

- Baseline binary: the macOS system `rsync` (`openrsync`), invoked as
  `rsync -a --stats` (`crsync -a --stats`).
- File contents are deterministic pseudo-random bytes (seeded), so runs are
  comparable across machines.
- Byte counts for crsync are parsed from its summary line ("sent N bytes",
  "literal", "matched"); for rsync from `--stats` ("Total sent", "Unmatched
  data", "Matched data").
- Machine load during the run: the repository's other threads share this
  device; medians of 3 runs are used to reduce noise.
