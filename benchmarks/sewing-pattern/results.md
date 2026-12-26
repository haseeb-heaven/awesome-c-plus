# sewing-pattern benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.0, C+ 0.3.3-alpha.
Default pattern: 24x16 mesh - 384 particles, 1,418 constraints (728 structural + 690 shear), 8 solver iterations, fixed 1/60 s step.
Run with `python3 benchmarks/sewing-pattern/bench.py --write` (regenerates this file from one run).

| Metric | Value |
| --- | --- |
| Release binary size (`bin/sewing-pattern`) | 118,496 bytes |
| 20,000-step `--bench` wall time | 8,309.12 ms |
| Per-step time | 415.46 us |
| Throughput | 2,407 steps/s |
| Settled max stretch ratio | 1.1201 |
| Settled average stretch deviation | 0.0062 |
| `--selftest` (10 checks, ~2,000 sim steps, 2 exports) | 1228 ms |
| SVG export (120 steps) | 12,340 bytes |
| JSON export (120 steps) | 53,881 bytes |
| GUI cold start (launch -> window visible) | 305.2 ms |
| RSS while running 60 fps preview | 86,896 KB |
| CPU while running 60 fps preview | 5.6 % |

Raw output:

```json
{
  "binary_bytes": 118496,
  "selftest_ms": 1228.46,
  "bench_steps": 20000,
  "total_ms": 8309.119,
  "us_per_step": 415.46,
  "steps_per_sec": 2407.0,
  "max_stretch": 1.1201,
  "avg_stretch": 0.0062,
  "svg_bytes": 12340,
  "json_bytes": 53881,
  "gui_startup_ms": 305.2,
  "idle_rss_kb": 86896,
  "idle_cpu_percent": 5.6
}
```

Notes:
* The solver arena is fixed at 2 MiB; the default mesh uses 63,376 bytes after init and the watermark never grows during stepping (asserted in `--selftest`). There is no allocation in `sew_step`.
* The CPU figure is the interactive preview redrawing the mesh at 60 fps while the simulation runs, not idle cost.
* Physics is deterministic: two fresh runs of `--steps 90` produce the same checksum and stretch numbers.
* The table and the embedded JSON are emitted from the same run, so they cannot drift apart.
* Absolute times fluctuate with host load (this is a shared build machine); compare ratios from one run, not across runs.
