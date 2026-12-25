# smoo benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Run with `python3 benchmarks/smoo/bench.py`.

| Metric | Value |
| --- | --- |
| Release binary size (`bin/smoo`) | 118,088 bytes |
| `--selftest` median of 5 runs | 17.07 ms |
| `--selftest` minimum | 11.06 ms |
| GUI cold start (launch → window title visible) | 769.6 ms |
| Idle RSS after 2.5 s | 93,664 KB |
| Idle CPU | 3.6 % |

Raw output:

```json
{
  "binary_bytes": 118088,
  "selftest_ms_median": 17.07,
  "selftest_ms_min": 11.06,
  "gui_startup_ms": 769.6,
  "idle_rss_kb": 93664,
  "idle_cpu_percent": 3.6
}
```

Notes:
* The selftest exercises insert/delete/undo/redo, a 150 KB insert that spills across three 64 KiB add-buffer chunks, byte-exact round-trip through disk, and arena growth.
* GUI RSS is dominated by SDL3 + the window surface; the arena itself is under 2 MB including undo snapshots.
