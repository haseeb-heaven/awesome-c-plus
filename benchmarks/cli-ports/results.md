# Blood CLI ports — combined benchmark (Modern C+ vs Blood originals)

Six Modern C+ ports measured against their Blood originals on this Apple Silicon MacBook Pro
(macOS arm64). The harness (`bench.py` + `measure.py`) runs the Blood and C+ binaries on the
same generated corpus, asserts an identical SHA-256 output digest (also checked against
`expected.json`) before timing, then records median wall time, peak RSS, binary size and ratios.

| Port | Blood original | Workload | Output SHA-256 | Blood ms | C+ ms | C+ vs Blood | Blood RSS | C+ RSS | Blood bytes | C+ bytes |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| cfd | bfd 0.1.5 | `--type f --no-ignore file_.*\.log$ tree` | `0a5670dd3704fa1d` | 4.84 | 5.95 | 1.23x slower | 4,160 KiB | 1,872 KiB | 1,599,088 | 119,872 |

Medians over the repeated runs; per-port details in `benchmarks/<port>/results.md`.

