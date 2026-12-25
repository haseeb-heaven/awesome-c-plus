# theos-reader benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Sample: `apps/theos-reader/samples/sample.txt` — 223,966 bytes, 1,439 lines, 25 chapters.
Run with `python3 benchmarks/theos-reader/bench.py`.

| Metric | Value |
| --- | --- |
| Release binary size (`bin/theos-reader`) | 123,024 bytes |
| Frame layout (42 rows/frame, 20,000 frames) | avg 1.981 µs, p50 1.790 µs, p95 3.580 µs, max 8.280 µs |
| Layout throughput | 21,205,160 rows/s |
| Cold CLI `--stats` (process start + open + mmap + 1.4k-line index) median of 5 | 9.57 ms |
| GUI cold start (launch → window visible) | 239.9 ms |
| Idle RSS | 86,080 KB |
| Idle CPU | 4.4 % |

Raw bench output:

```text
frames=20000 rows_per_frame=42 avg_us=1.981 p50_us=1.790 p95_us=3.580 max_us=8.280 rows_per_sec=21205159.9
```

Notes:
* Frame measurement batches 100 frames per clock sample to get sub-microsecond resolution (the host clock ticks at 1 µs). Each frame resets the arena and lays out 42 rows into it, then touches every row (`len + style`) so the work cannot be optimized away.
* The layout allocation count stays constant across frames (verified in `--selftest`), i.e. the arena is reused rather than growing.
