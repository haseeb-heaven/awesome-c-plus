# cdu — Modern C+ port of Blood bdu 0.1.3

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bdu 0.1.3 (`bdu`) | 1,351,088 |
| C+ `cdu` | 136,832 (0.10x) |

Workload: `bdu --apparent -s tree`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `79dbf964ea5b9466b3b62bc1bc1631a78a5469b9f724c57bb4e32dd0e85e495f`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 10.12 ms | 8.92 ms | 0.88x faster |
| Peak RSS | 3,488 KiB | 2,112 KiB | 0.61x |
| Binary size | 1,351,088 bytes | 136,832 bytes | 0.10x |

Medians over 41 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
