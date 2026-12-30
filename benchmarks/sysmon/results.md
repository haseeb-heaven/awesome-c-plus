# sysmon — Modern C+ port of Goose sysmon

Baseline: the Goose `sysmon` v2.2.1 macOS arm64 release binary (`sysmon-macos-arm64`), the same
program compiled from `src/console/sysmon/sysmon.goose` with its native C telemetry probe. Both
binaries sample the same live host through Mach/sysctl/libproc/statvfs.

Run: `python3 benchmarks/sysmon/bench.py` (10 end-to-end process runs per workload, median).

| Workload | Goose (ms) | C+ (ms) | C+ / Goose |
| --- | ---: | ---: | ---: |
| `--once` (telemetry + plain summary) | 73.34 | 71.66 | 0.98x faster |
| `--ansi-dump` (96x28 TrueColor frame) | 73.95 | 71.24 | 0.96x faster |
| `--test` (probes + formatters + headless TUI) | 138.58 | 138.21 | 1.00x |

| Metric | Goose | C+ | C+ / Goose |
| --- | ---: | ---: | ---: |
| Peak RSS (`--once`) | 2,015,232 KiB | 1,818,624 KiB | 0.90x |
| Binary size | 164,712 bytes | 135,352 bytes | 0.82x |

Measured on this Apple Silicon MacBook Pro (macOS arm64, C+ 0.4.0-alpha). `--once` and `--test`
include the 60 ms two-sample CPU tick probe by design. macOS `/usr/bin/time -l` reports a large
maximum resident set size for every process on this host (a bare `true` reports ~900 MiB); the
numbers are included for a like-for-like comparison only.
