# cfd benchmark results

Measured on 2026-12-24 on a MacBook Pro (Apple M2, 8 cores, 8 GiB RAM,
macOS 27.2.1 / Darwin arm64) with the fixed corpus harness moved from c-plus
(`benchmarks/cli-ports/measure.py --repeats 5 --min-seconds 10`). Every timed
sample lasted at least 10 s and each run's stdout SHA-256 was checked against
`benchmarks/cli-ports/expected.json` (PASS, identical digest on both sides).

| Port | Blood ref | C+ median s | Blood median s | C+ / Blood time | C+ bytes | Blood bytes |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| cfd | bfd 0.1.5 | 0.0126 | 0.0089 | 1.42x slower | 110,048 | 1,599,088 |

Run `python3 benchmarks/cfd/bench.py` for a fresh measurement on this
machine, or `benchmarks/cli-ports/run_suite.sh` for the full cross-tool
comparison.
