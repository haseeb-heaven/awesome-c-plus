# cgdb benchmark results

Measured on this machine: Darwin arm64, macOS arm64, C+ 0.3.3-alpha release build.

Baseline: LLDB's `-b -s <script>` batch mode doing the same work. Per-operation figures subtract the measured start-up time and divide by the number of operations in the session, so they isolate the frontend + protocol cost.

| Benchmark | Unit | cgdb (C+ frontend) | LLDB batch baseline | Verdict |
| --- | --- | ---: | ---: | --- |
| start-up to breakpoint (break + run) | ms | 442.97 | 434.15 | parity (1.02x) |
| locals query (per op) | ms | 0.095 | 0.016 | cgdb 6.04x slower |
| registers query (per op) | ms | 3.46 | 0.034 | cgdb 100.98x slower |
| memory read 64 B (per op) | ms | 1.58 | 1.19 | cgdb 1.33x slower |
| stepping rate (`next` per second) | steps/s | 280.39 | 265.61 | cgdb 1.06x faster |
| frontend source render (`list`) | ops/s | 178,310 | - | cgdb frontend only (no LLDB baseline) |

Reading the table: start-up is dominated by LLDB's own launch; the per-operation rows isolate the frontend + JSON protocol cost. `registers` is the heaviest query because a full register dump is ~17 KB of JSON (GPR + FP/NEON sets) that the C+ frontend parses into a tree on every call. Timings vary with machine load; re-run the script to refresh.

Reproduce with `python3 benchmarks/cgdb/bench.py --write` (start-up median of 3; 200 locals, 50 register dumps, 100 memory reads, 300 steps, 20000 list renders per session).
