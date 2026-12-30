# devbox — Modern C+ port of Goose devbox

Baseline: the Goose `devbox` v2.2.1 macOS arm64 release binary (`devbox-macos-arm64`), the same
program compiled from `src/cli/devbox/devbox.goose`. Both binaries produce byte-identical output
for the deterministic commands (`--help`, `--test`, `hash`, `b64`, `stats`, error paths).

Run: `python3 benchmarks/devbox/bench.py` (15 end-to-end process runs per workload, median).

| Workload | Goose (ms) | C+ (ms) | C+ / Goose |
| --- | ---: | ---: | ---: |
| `stats` on a 256 KiB corpus | 4.89 | 6.07 | 1.24x slower |
| `b64 encode` (512 B) | 3.94 | 3.15 | 0.80x faster |
| `uuid --v4 -n 100` | 3.80 | 3.85 | 1.01x |
| `--test` (self tests) | 4.07 | 4.18 | 1.03x |

| Metric | Goose | C+ | C+ / Goose |
| --- | ---: | ---: | ---: |
| Binary size | 128,840 bytes | 117,112 bytes | 0.91x |

Measured on this Apple Silicon MacBook Pro (macOS arm64, C+ 0.4.0-alpha). `stats` is slower
because C+ keeps runtime safety checks enabled in its release build; the other commands run at
parity or faster.
