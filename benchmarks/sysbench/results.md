# sysbench — Modern C+ port of Goose sysbench

Baseline: the Goose `sysbench` v2.2.1 macOS arm64 release binary (`sysbench-macos-arm64`), the
same program compiled from `src/cli/sysbench/sysbench.goose`. Both binaries run the identical
four self-verifying workloads (same sieve counts, Mandelbrot iteration order, splitmix64-seeded
quicksort input, and 4096-byte chunk memory hash).

Run: `python3 benchmarks/sysbench/bench.py` (7 `--quick --json` runs per binary, median).

| Workload | Goose (ms) | C+ (ms) | C+ / Goose |
| --- | ---: | ---: | ---: |
| Prime Sieve (200K) | 0.20 | 0.50 | 2.50x slower |
| Mandelbrot (256x256) | 4.50 | 5.60 | 1.24x slower |
| Quicksort (50K i64) | 2.90 | 2.90 | 1.00x |
| Mem Hash (2 MB) | 0.20 | 0.30 | 1.50x slower |
| End-to-end process | 13.62 | 18.19 | 1.34x slower |

| Metric | Goose | C+ | C+ / Goose |
| --- | ---: | ---: | ---: |
| Binary size | 111,352 bytes | 99,816 bytes | 0.90x |

Measured on this Apple Silicon MacBook Pro (macOS arm64, C+ 0.4.0-alpha). The C+ release build
keeps runtime bounds/safety checks enabled, which is the main cost on the tight sieve and hash
loops; quicksort and the end-to-end run stay close to the original.
