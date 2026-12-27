# cmemprof — benchmark results

Measured on this machine with no network access.

- Machine: Darwin 27.2.0 (arm64)
- C+ compiler: `c+ 0.4.0-alpha`, `--release --default --no-werror --sanitize=none`
- Workload: `benchmarks/cmemprof/heavy.c` — 150,000 iterations of malloc/realloc/free
  (303,001 trace events, 53.2 MiB trace)
- Median of 5 runs (analyzer: median of 5 runs)

Reproduce: `python3 benchmarks/cmemprof/bench.py --write`

## 1. Interposer runtime overhead

The interposer is compiled by C+ into `libcmemprof.dylib` and loaded into the
(unmodified, C-compiled) heavy workload. Time is the full wall time of the
`cmemprof run` invocation, including process start-up and the report.

| Configuration | Median (s) | Overhead vs native |
| --- | ---: | ---: |
| Native (no interposer) | 0.0093 | 1.0x |
| Interposer only, `CMEMPROF_DEPTH=0`, trace discarded | 0.0493 | 5.3x slower |
| `cmemprof run --backtrace-depth 0` (writes trace + reports) | 0.2716 | 29.3x slower |
| `cmemprof run --backtrace-depth 6` (stacks + reports) | 0.2953 | 31.8x slower |

The interposer-only row isolates the cost of recording events in memory (the
hash table, the quarantine and the 1 MiB output buffer). The `run` rows add
writing the 53.2 MiB trace to disk and parsing it back for the report,
which dominates end-to-end wall time at this workload size.

Each allocation is logged with size, generation, timestamp and optional stack;
frames are captured by `backtrace()` and filtered to the profiled program.
Disabling stacks (`--backtrace-depth 0`) removes the backtrace cost and is the
fastest way to run a large workload; the default depth gives leak stack traces.

## 2. Trace analysis throughput (C+ vs Python reference)

Both analyzers read the same binary trace and compute allocation/free counts and
peak live bytes/bytes (`cmemprof report --leaks-only --format json --no-symbols`
versus the Python reference analyzer in `bench.py`, which additionally builds
the JSON summary from the trace).

| Implementation | Median (s) | Speed |
| --- | ---: | --- |
| Python reference analyzer | 0.1773 | 1.0x |
| **cmemprof (C+ analyzer)** | **0.0277** | **6.40x faster** |

Verdict: **C+ faster 6.4x**. Sample counts match exactly:
allocations 153,000, frees 153,000,
peak 9,219 B / 65 blocks,
live at end 0 B / 0 blocks.

## Notes

- The Python analyzer performs only the summary replay (no stack aggregation or
  report formatting); the C+ analyzer also interns call-stack sites and emits
  the full JSON report (timeline and top sites), so the comparison is
  conservative in Python's favour.
- Numbers are wall-clock times on the machine above; absolute values vary by
  machine.
