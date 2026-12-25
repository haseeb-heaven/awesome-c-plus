# smoo benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Run with `python3 benchmarks/smoo/bench.py`.

| Metric | Value |
| --- | --- |
| Release binary size (`bin/smoo`) | 95,032 bytes |
| `--selftest` median of 5 runs | 5.38 ms |
| `--selftest` minimum | 4.92 ms |
| GUI cold start (launch → window title visible) | 239.3 ms |
| Idle RSS after 2.5 s | 107,216 KB |
| Idle CPU | 0.0 % |

Raw output:

```json
{
  "binary_bytes": 95032,
  "selftest_ms_median": 5.38,
  "selftest_ms_min": 4.92,
  "gui_startup_ms": 239.3,
  "idle_rss_kb": 107216,
  "idle_cpu_percent": 0.0
}
```

Notes:
* The selftest exercises insert/delete/undo/redo, a 150 KB insert that spills across three 64 KiB add-buffer chunks, byte-exact round-trip through disk, and arena growth.
* GUI RSS is dominated by SDL3 + the window surface; the arena itself is under 2 MB including undo snapshots.
