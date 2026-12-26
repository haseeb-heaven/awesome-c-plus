# chtop benchmark results

Machine: Darwin 27.2.0 arm64 (Apple Silicon MacBook Pro).

Measured with `python3 benchmarks/chtop/bench.py --write`.

| Metric | Measured | Baseline |
| --- | --- | --- |
| Full process scan (97 processes, 190 threads) | 0.788 ms | — |
| Visible list build (filter + sort) | 0.096 ms | — |
| Frame render, 120×40 | 1178 fps | — |
| Thread list scan | 0.021 ms (8 threads) | — |
| `chtop --snapshot` (120×40, end to end) | 11.96 ms | `ps -axo` 60.14 ms |
| `chtop --json` (end to end) | 54.05 ms | `top -l 1` 568.49 ms |

Notes:

- `chtop --snapshot` and `chtop --json` include process start, one scan and the
  render/serialise; the `ps` and `top` columns are full CLI invocations as well.
- The internal scan figure is the cost of walking libproc (macOS) or /proc (Linux)
  for every process with no rendering.
- Absolute timings on this shared MacBook Pro drift with system load; the
  paired measurements in a single invocation are the meaningful comparison.
