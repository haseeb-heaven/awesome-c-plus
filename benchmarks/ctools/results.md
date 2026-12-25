# ctools — Modern C+ port of Blood blood-tools 0.2.1

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood blood-tools 0.2.1 (`blood-tools`) | 369,648 |
| C+ `ctools` | 281,912 (0.76x) |

Workload: `blood-tools shim --all --dir <scratch>`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `3196f2b090498c2791b22a26141af0e60d53a7caaf8f9f59fef0e366ec4f24a0`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 41.51 ms | 5.13 ms | 0.12x faster |
| Peak RSS | 2,256 KiB | 1,952 KiB | 0.87x |
| Binary size | 369,648 bytes | 281,912 bytes | 0.76x |

Medians over 11 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
