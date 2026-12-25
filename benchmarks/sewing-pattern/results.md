# sewing-pattern benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Default pattern: 24×16 mesh — 384 particles, 1,418 constraints (728 structural + 690 shear), 8 solver iterations, fixed 1/60 s step.
Run with `python3 benchmarks/sewing-pattern/bench.py`.

| Metric | Value |
| --- | --- |
| Release binary size (`bin/sewing-pattern`) | 96,896 bytes |
| 20,000-step `--bench` wall time | 4,406.96 ms |
| Per-step time | 220.35 µs |
| Throughput | 4,538 steps/s (~86× realtime at 60 Hz) |
| Settled max stretch ratio | 1.1201 |
| Settled average stretch deviation | 0.0062 |
| `--selftest` (10 checks, ~2,000 sim steps, 2 exports) | 450 ms |
| SVG export (120 steps) | 12,340 bytes |
| JSON export (120 steps) | 53,881 bytes |
| GUI cold start (launch → window visible) | 370.8 ms |
| RSS while running 60 fps preview | 124,352 KB |
| CPU while running 60 fps preview | 21.9 % (one core) |

Raw output:

```json
{
  "binary_bytes": 96896,
  "selftest_ms": 450.03,
  "bench_steps": 20000,
  "total_ms": 4406.957,
  "us_per_step": 220.35,
  "steps_per_sec": 4538.0,
  "max_stretch": 1.1201,
  "avg_stretch": 0.0062,
  "svg_bytes": 12340,
  "json_bytes": 53881,
  "gui_startup_ms": 370.8,
  "idle_rss_kb": 124352,
  "idle_cpu_percent": 21.9
}
```

Notes:
* The solver arena is fixed at 2 MiB; the default mesh uses 63,376 bytes after init and the watermark never grows during stepping (asserted in `--selftest`). There is no allocation in `sew_step`.
* The 22 % CPU figure is the interactive preview redrawing the mesh at 60 fps while the simulation runs, not idle cost.
* Physics is deterministic: two fresh runs of `--steps 90` produce the same checksum and stretch numbers.
