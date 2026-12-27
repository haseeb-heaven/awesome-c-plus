# Blood CLI ports — combined benchmark (Modern C+ vs Blood originals)

Six Modern C+ ports measured against their Blood originals on this Apple Silicon MacBook Pro
(macOS arm64). The harness (`bench.py` + `measure.py`) runs the Blood and C+ binaries on the
same generated corpus, asserts an identical SHA-256 output digest (also checked against
`expected.json`) before timing, then records median wall time, peak RSS, binary size and ratios.

| Port | Blood original | Workload | Output SHA-256 | Blood ms | C+ ms | C+ vs Blood | Blood RSS | C+ RSS | Blood bytes | C+ bytes |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| cgrep | bgrep 0.1.9 | `--no-heading -n -F needle_7f3a tree` | `f50f56b55cc2d65b` | 21.65 | 22.14 | 1.02x slower | 5,584 KiB | 3,072 KiB | 4,004,480 | 155,944 |
| cfd | bfd 0.1.5 | `--type f --no-ignore file_.*\.log$ tree` | `0a5670dd3704fa1d` | 10.83 | 9.77 | 0.90x faster | 4,000 KiB | 2,096 KiB | 1,599,088 | 137,216 |
| cdu | bdu 0.1.3 | `--apparent -s tree` | `79dbf964ea5b9466` | 10.12 | 8.92 | 0.88x faster | 3,488 KiB | 2,112 KiB | 1,351,088 | 136,832 |
| cjq | bjq 0.1.2 | `-c .[] \| select(.score >= 90) \| {id, name} data.json` | `a4ee6a1fdddf3593` | 43.56 | 22.27 | 0.51x faster | 9,216 KiB | 6,976 KiB | 3,020,928 | 317,776 |
| cawk | bawk 0.1.3 | `-F 	 $3 >= 900 { sum += $3; n++ } END { printf "%d %.2f\n", n, sum / n } records.tsv` | `043784dc28de28af` | 22.06 | 15.72 | 0.71x faster | 2,816 KiB | 1,984 KiB | 1,332,672 | 317,864 |
| ctools | blood-tools 0.2.1 | `shim --all --dir <scratch>` | `3196f2b090498c27` | 52.51 | 9.55 | 0.18x faster | 2,256 KiB | 1,776 KiB | 369,648 | 282,824 |

Medians over the repeated runs; per-port details in `benchmarks/<port>/results.md`.

