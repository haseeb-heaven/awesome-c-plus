# cfd — Modern C+ port of Blood bfd 0.1.5

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bfd 0.1.5 (`bfd`) | 1,599,088 |
| C+ `cfd` | 118,576 (0.07x) |

Workload: `bfd --type f --no-ignore file_.*\.log$ tree`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `0a5670dd3704fa1d3161595953f85672b4ba6ed6f0e02971117c477427338d07`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 5.69 ms | 7.71 ms | 1.36x slower |
| Peak RSS | 4,080 KiB | 1,872 KiB | 0.46x |
| Binary size | 1,599,088 bytes | 118,576 bytes | 0.07x |

Medians over 11 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
