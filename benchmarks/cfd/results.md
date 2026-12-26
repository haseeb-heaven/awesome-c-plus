# cfd — Modern C+ port of Blood bfd 0.1.5

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bfd 0.1.5 (`bfd`) | 1,599,088 |
| C+ `cfd` | 119,872 (0.07x) |

Workload: `bfd --type f --no-ignore file_.*\.log$ tree`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `0a5670dd3704fa1d3161595953f85672b4ba6ed6f0e02971117c477427338d07`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 6.18 ms | 7.92 ms | 1.28x slower |
| Peak RSS | 4,144 KiB | 1,872 KiB | 0.45x |
| Binary size | 1,599,088 bytes | 119,872 bytes | 0.07x |

Medians over 11 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
