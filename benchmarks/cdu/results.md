# cdu — Modern C+ port of Blood bdu 0.1.3

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bdu 0.1.3 (`bdu`) | 1,351,088 |
| C+ `cdu` | 136,128 (0.10x) |

Workload: `bdu --apparent -s tree`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `79dbf964ea5b9466b3b62bc1bc1631a78a5469b9f724c57bb4e32dd0e85e495f`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 6.26 ms | 6.45 ms | 1.03x slower |
| Peak RSS | 3,504 KiB | 2,208 KiB | 0.63x |
| Binary size | 1,351,088 bytes | 136,128 bytes | 0.10x |

Medians over 11 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
