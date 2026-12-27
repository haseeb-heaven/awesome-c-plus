# cprof — benchmark results

Measured on this machine with `python3 benchmarks/cprof/bench.py --write`; median of 7 runs (end-to-end wall time, nothing estimated).

- Machine: macOS-27.2.1-arm64-arm-64bit-Mach-O (arm64)
- C+ compiler: `/Users/haseeb-mir/.capy/work/cplus-sdk-0.4.0/bin/c+`
- Workload: `apps/cprof/examples/workload.cp` (mix_hash + fib + insertion_sort), 458 rounds ≈ 1.128 s unprofiled
- Sampling: default 5 ms interval (200 Hz) unless noted

## Profile a running C+ workload for 1 second

| Profiler | Wall time (s) | Samples captured | Relative |
| --- | ---: | ---: | ---: |
| macOS `sample <pid> 1` (built-in baseline) | 4.912 | n/a | 1.00x |
| **cprof run --duration 1** | **1.012** | 130 | **4.86x faster** |

Verdict: **C+ faster 4.9x** — cprof profiles a live 1-second window and writes its report in 1.01 s end to end, while macOS `sample` finishes in 4.91 s (the built-in tool samples at 1 ms and spends several seconds post-processing).

`sample` runs: 5.19, 4.91, 4.91, 4.93, 4.90 s. `sample` samples every 1 ms; cprof defaults to 5 ms.

## cprof sampling overhead (agent + report, target runs to completion)

| Run | Wall time (s) | Overhead |
| --- | ---: | ---: |
| Workload unprofiled (baseline) | 1.128 | — |
| Workload under `cprof run` | 1.297 | +169 ms (15.0%) |

Samples captured: 145 (median). Profiled runs: 1.297, 2.040, 1.313, 1.412, 1.261, 1.049, 1.084 s.

## Report format cost (1-second profile window, total wall time)

| Output | Wall time (s) |
| --- | ---: |
| text | 1.009 |
| text + --tree | 1.009 |
| --json | 1.008 |
| --folded | 1.012 |
| --json + --flamegraph | 1.012 |

Every format is generated in-process from the same symbolised sample set; the differences are dominated by the 1-second sampling window.

## Notes

- Both profilers are given a workload that keeps running past the 1-second window; only the first second is sampled.
- cprof injects `libcprof_agent.dylib` at launch with `DYLD_INSERT_LIBRARIES` and symbolises offsets against the target's Mach-O symbol table.
- Overhead is dominated by process start, the injected agent thread waking every 5 ms, and symbolisation of the captured stacks.
- `sample` is a system binary (macOS), so it is the fair 'original' baseline for sampling a running process on this platform.

