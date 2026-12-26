# cjq — Modern C+ port of Blood bjq 0.1.2

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bjq 0.1.2 (`bjq`) | 3,020,928 |
| C+ `cjq` | 317,312 (0.11x) |

Workload: `bjq -c .[] | select(.score >= 90) | {id, name} data.json`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `a4ee6a1fdddf3593e326e88f1e38d55f3c869d5bd513b682b25e2b57c2f1a7b6`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 25.97 ms | 23.49 ms | 0.91x faster |
| Peak RSS | 9,216 KiB | 51,296 KiB | 5.57x |
| Binary size | 3,020,928 bytes | 317,312 bytes | 0.11x |

Medians over 11 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
