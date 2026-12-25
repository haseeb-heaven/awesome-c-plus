# Blood CLI ports — combined benchmark (Modern C+ vs Blood originals)

Six Modern C+ ports measured against their Blood originals on this Apple Silicon MacBook Pro
(macOS arm64). The harness (`bench.py` + `measure.py`) runs the Blood and C+ binaries on the
same generated corpus, asserts an identical SHA-256 output digest (also checked against
`expected.json`) before timing, then records median wall time, peak RSS, binary size and ratios.

| Port | Blood original | Workload | Output SHA-256 | Blood ms | C+ ms | C+ vs Blood | Blood RSS | C+ RSS | Blood bytes | C+ bytes |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| cgrep | bgrep 0.1.9 | `--no-heading -n -F needle_7f3a tree` | `f50f56b55cc2d65b` | 15.10 | 23.62 | 1.56x slower | 5,584 KiB | 4,576 KiB | 4,004,480 | 137,960 |
| cfd | bfd 0.1.5 | `--type f --no-ignore file_.*\.log$ tree` | `0a5670dd3704fa1d` | 5.69 | 7.71 | 1.36x slower | 4,080 KiB | 1,872 KiB | 1,599,088 | 118,576 |
| cdu | bdu 0.1.3 | `--apparent -s tree` | `79dbf964ea5b9466` | 6.46 | 8.05 | 1.25x slower | 3,504 KiB | 2,240 KiB | 1,351,088 | 135,008 |
| cjq | bjq 0.1.2 | `-c .[] \| select(.score >= 90) \| {id, name} data.json` | `a4ee6a1fdddf3593` | 31.30 | 50.41 | 1.61x slower | 9,216 KiB | 87,792 KiB | 3,020,928 | 299,536 |
| cawk | bawk 0.1.3 | `-F 	 $3 >= 900 { sum += $3; n++ } END { printf "%d %.2f\n", n, sum / n } records.tsv` | `043784dc28de28af` | 18.42 | 31.45 | 1.71x slower | 2,832 KiB | 1,872 KiB | 1,332,672 | 316,504 |
| ctools | blood-tools 0.2.1 | `shim --all --dir <scratch>` | `3196f2b090498c27` | 41.51 | 5.13 | 0.12x faster | 2,256 KiB | 1,952 KiB | 369,648 | 281,912 |

Medians over the repeated runs; per-port details in `benchmarks/<port>/results.md`.

