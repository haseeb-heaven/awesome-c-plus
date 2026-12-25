# cawk benchmark results

Measured on 2026-12-24 on a MacBook Pro (Apple M2, 8 cores, 8 GiB RAM,
macOS 27.2.1 / Darwin arm64) with the fixed corpus harness moved from c-plus
(`benchmarks/cli-ports/measure.py --repeats 5 --min-seconds 10`). Every timed
sample lasted at least 10 s and each run's stdout SHA-256 was checked against
`benchmarks/cli-ports/expected.json` (PASS, identical digest on both sides).

| Port | Blood ref | C+ median s | Blood median s | C+ / Blood time | C+ bytes | Blood bytes |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| cawk | bawk 0.1.3 | 0.0356 | 0.0212 | 1.68x slower | 291,528 | 1,332,672 |

Run `python3 benchmarks/cawk/bench.py` for a fresh measurement on this
machine, or `benchmarks/cli-ports/run_suite.sh` for the full cross-tool
comparison.
