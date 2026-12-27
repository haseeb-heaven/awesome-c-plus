# cfd — Modern C+ port of Blood bfd 0.1.5

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bfd 0.1.5 (`bfd`) | 1,599,088 |
| C+ `cfd` | 137,216 (0.09x) |

Workload: `bfd --type f --no-ignore file_.*\.log$ tree`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `0a5670dd3704fa1d3161595953f85672b4ba6ed6f0e02971117c477427338d07`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 10.83 ms | 9.77 ms | 0.90x faster |
| Peak RSS | 4,000 KiB | 2,096 KiB | 0.52x |
| Binary size | 1,599,088 bytes | 137,216 bytes | 0.09x |

Medians over 41 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
