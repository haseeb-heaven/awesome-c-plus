# theos-reader benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Sample: `apps-desktop/theos-reader/samples/sample.txt` — 223,966 bytes, 1,439 lines, 25 chapters.
Run with `python3 benchmarks/theos-reader/bench.py`.

| Metric | Value |
| --- | --- |
| Release binary size (`bin/theos-reader`) | 97,488 bytes |
| Frame layout (42 rows/frame, 20,000 frames, batched ×100 samples) | avg 0.200 µs, p50 0.200 µs, p95 0.210 µs, max 0.240 µs |
| Layout throughput | 209,842,618 rows/s |
| Cold CLI `--stats` (process start + open + mmap + 1.4k-line index) median of 5 | 7.84 ms |
| GUI cold start (launch → window visible) | 314.0 ms |
| Idle RSS | 122,576 KB |
| Idle CPU | 0.1 % |

Raw bench output:

```text
frames=20000 rows_per_frame=42 avg_us=0.200 p50_us=0.200 p95_us=0.210 max_us=0.240 rows_per_sec=209842618.0
```

Notes:
* Frame measurement batches 100 frames per clock sample to get sub-microsecond resolution (the host clock ticks at 1 µs). Each frame resets the arena and lays out 42 rows into it, then touches every row (`len + style`) so the work cannot be optimized away.
* The layout allocation count stays constant across frames (verified in `--selftest`), i.e. the arena is reused rather than growing.
