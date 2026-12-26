# cprometheus — benchmark results

Measured on this machine, no network access (all servers bind 127.0.0.1).

- Machine: Darwin 27.2.0 (arm64), arm
- Python baseline: CPython 3.15.3
- Workload: 200,000 exposition samples across 500 series (13,150,922 bytes), 200 query iterations per query
- C+ compiler: `c+ 0.3.3-alpha`, `--release --sanitize=none` (default safe mode kept)

Reproduce: `python3 benchmarks/cprometheus/bench.py --write`

## Parser throughput

| Implementation | Samples/s | Throughput | Time for workload |
| --- | ---: | ---: | ---: |
| **cprometheus (C+)** | **915,755** | **57.43 MB/s** | 218.4 ms |
| Python reference parser | 83,462 | 5.23 MB/s | 2396.3 ms |

C+ parser is **10.97x** the Python reference parser here (median of 3 runs each).

## TSDB ingestion (in-process append)

| Metric | Value |
| --- | ---: |
| Samples appended | 200,000 |
| Series interned | 500 |
| Append rate | **290,741 samples/s** (687.9 ms) |

## PromQL query latency (in-process, engine only)

| Query | Avg µs/query | Best µs/query | Result size |
| --- | ---: | ---: | ---: |
| `bench_metrics{idx="0"}` | 120.4 | 26.0 | 1 |
| `sum by (job) (bench_metrics)` | 170.9 | 76.0 | 1 |
| `sum(rate(bench_metrics[1m]))` | 11069.6 | 2052.0 | 1 |
| `avg(bench_metrics)` | 221.1 | 53.0 | 1 |

## End-to-end (HTTP API on 127.0.0.1)

| Metric | Value |
| --- | ---: |
| First scrape after launch | 42.6 ms |
| Instant selector query (round trip) | 1.70 ms avg (0.30 ms p50, 0.14 ms min) |
| `sum by (job)` query | 0.36 ms avg |
| `rate(...[1m])` query | 0.27 ms avg |
| `query_range` (15 points) | 0.28 ms avg |
| Server RSS after workload | 6.0 MB |
| `parse` CLI on 10,000 samples (incl. process start) | 136.1 ms |

## Notes

- The Python baseline is a simple line/regex reference parser of the same grammar subset (`float()` + label regex), not a production Prometheus parser.
- No Prometheus server binary (`prometheus`/`promtool`) is installed on this machine, so the comparison is against the Python reference only.
- `query_range` timing includes an HTTP connection per request (the server closes connections after each response).
