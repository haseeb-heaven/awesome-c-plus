# cgrep — Modern C+ port of Blood bgrep 0.1.9

Digest-checked against the Blood original on the same generated corpus (`benchmarks/cli-ports/gen_corpus.py`): both binaries must produce the same SHA-256 output before anything is timed.

| Binary | Bytes |
| --- | ---: |
| Blood bgrep 0.1.9 (`bgrep`) | 4,004,480 |
| C+ `cgrep` | 155,944 (0.04x) |

Workload: `bgrep --no-heading -n -F needle_7f3a tree`

Output SHA-256 (identical for Blood, C+ and `expected.json`): `f50f56b55cc2d65b9c63497da0fec247fbcdeaf4f05693ab77e6ccb944a4e1b6`

| Metric | Blood | C+ | C+ / Blood |
| --- | ---: | ---: | ---: |
| Median wall time | 21.65 ms | 22.14 ms | 1.02x slower |
| Peak RSS | 5,584 KiB | 3,072 KiB | 0.55x |
| Binary size | 4,004,480 bytes | 155,944 bytes | 0.04x |

Medians over 41 end-to-end process runs on this Apple Silicon MacBook Pro (macOS arm64); wall time is measured around the process, peak RSS is `ru_maxrss` from `/usr/bin/time -l`. Corpus and methodology: [benchmarks/cli-ports/README.md](../../benchmarks/cli-ports/README.md).
