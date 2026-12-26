# Blood CLI ports — combined benchmark (Modern C+ vs Blood originals)

Six Modern C+ ports measured against their Blood originals on this Apple Silicon MacBook Pro
(macOS arm64). The harness (`bench.py` + `measure.py`) runs the Blood and C+ binaries on the
same generated corpus, asserts an identical SHA-256 output digest (also checked against
`expected.json`) before timing, then records median wall time, peak RSS, binary size and ratios.

| Port | Blood original | Workload | Output SHA-256 | Blood ms | C+ ms | C+ vs Blood | Blood RSS | C+ RSS | Blood bytes | C+ bytes |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| ctools | blood-tools 0.2.1 | `shim --all --dir <scratch>` | `3196f2b090498c27` | 39.02 | 3.87 | 0.10x faster | 2,256 KiB | 1,952 KiB | 369,648 | 283,080 |

Medians over the repeated runs; per-port details in `benchmarks/<port>/results.md`.

