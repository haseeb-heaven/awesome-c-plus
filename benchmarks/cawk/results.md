# cawk — Modern C+ port of Blood bawk 0.1.3

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bawk 0.1.3 (`bawk`) | 1,332,672 |
| C+ `cawk` | 316,504 (0.24x) |

Workload: `bawk -F 	 $3 >= 900 { sum += $3; n++ } END { printf "%d %.2f\n", n, sum / n } records.tsv`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `043784dc28de28afa7e122192086b84842cdea1757382010c17b0e865f90ef7c`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 18.42 ms | 31.45 ms | 1.71x slower |
| Peak RSS | 2,832 KiB | 1,872 KiB | 0.66x |
| Binary size | 1,332,672 bytes | 316,504 bytes | 0.24x |

Medians over 11 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
