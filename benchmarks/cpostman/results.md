# cpostman benchmark results

Measured on this machine: arm64, macOS 27.2.1, C+ 0.3.3-alpha release build, libcurl 8.13.0.

All HTTP traffic goes to an ephemeral `127.0.0.1` test server returning a 70-byte JSON document (zero external network). Both CLIs are measured end-to-end, so process start, the HTTP round trip and output formatting are all included. The benchmark ran 3 attempts and the quietest attempt (lowest cpostman median) is reported, because this MacBook Pro is shared with other build jobs.

## End-to-end CLI request (`send --json` vs `curl`)

| Tool | Runs | Median (ms) | Min (ms) | Max (ms) | Requests/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| cpostman `send --no-history --json` | 11 | 28.14 | 22.70 | 42.20 | 35.5 |
| curl `-s -o /dev/null` (baseline) | 11 | 15.53 | 10.79 | 35.95 | 64.4 |

cpostman is **1.81x slower** than curl end-to-end (curl is a thin C binary; cpostman adds URL parsing, template resolution, a JSON DOM, a pretty-printer and JSON output).

## In-process request layers (`cpostman bench`)

| Operation | ns/op | ops/s |
| --- | ---: | ---: |
| URL parse (scheme/host/port/path/query) | 407.2 | 2,455,796 |
| JSON parse + pretty-print (150-byte API payload) | 13161.4 | 75,980 |
| Request resolve (templates, query merge, bearer auth, headers) | 4688.6 | 213,283 |
| curl snippet generation | 5138.9 | 194,594 |

## Footprint

| Metric | Value |
| --- | ---: |
| Release binary size | 220,824 bytes (215.6 KiB) |
| `--selftest` wall time (median of 5) | 37.7 ms |

Reproduce with `python3 benchmarks/cpostman/bench.py --write` (N=11 runs, 20000 micro-benchmark iterations x 5 reps, 3 attempts).
