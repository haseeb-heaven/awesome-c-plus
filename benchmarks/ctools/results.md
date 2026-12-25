# ctools benchmark results

Measured on 2026-12-24 on a MacBook Pro (Apple M2, 8 cores, 8 GiB RAM,
macOS 27.2.1 / Darwin arm64) with the fixed corpus harness moved from c-plus
(`benchmarks/cli-ports/measure.py --repeats 5 --min-seconds 10`). Every timed
sample lasted at least 10 s and each run's stdout SHA-256 was checked against
`benchmarks/cli-ports/expected.json` (PASS, identical digest on both sides).

| Port | Blood ref | C+ median s | Blood median s | C+ / Blood time | C+ bytes | Blood bytes |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| ctools | blood-tools 0.2.1 | 0.0068 | 0.0380 | 0.18x (5.6x faster) | 273,528 | 369,648 |

Run `python3 benchmarks/ctools/bench.py` for a fresh measurement on this
machine, or `benchmarks/cli-ports/run_suite.sh` for the full cross-tool
comparison.
