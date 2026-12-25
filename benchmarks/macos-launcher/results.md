# macos-launcher benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Run with `python3 benchmarks/macos-launcher/bench.py`.

| Metric | Value |
| --- | --- |
| Release binary size (`bin/macos-launcher`) | 99,616 bytes |
| Apps indexed from /Applications + /System/Applications + ~/Applications | 127 |
| Cold CLI query `--query chr` median (5 runs, includes process start) | 4.52 ms |
| Cold CLI query minimum | 4.21 ms |
| In-process query latency (`--bench`, 20,000 queries of "chr" over 127 apps) | 2.835 µs/query |
| GUI cold start (launch → window visible) | 261.8 ms |
| Idle RSS | 84,960 KB |
| Idle CPU | 0.1 % (sampled 1.5 s after launch) |

Raw output:

```json
{
  "binary_bytes": 99616,
  "indexed_apps": 127,
  "query_chr_ms_median": 4.52,
  "query_chr_ms_min": 4.21,
  "in_process_query_us": 2.835,
  "gui_startup_ms": 261.8,
  "idle_rss_kb": 84960,
  "idle_cpu_percent": 0.1
}
```

Notes:
* The CLI query number is dominated by process launch; the in-process measurement (`macos-launcher --bench`) shows the prefix-bucket fuzzy matcher itself takes 2.835 µs per query over the 127 indexed apps (2 hits on average for "chr").
* The synthetic ranking tests in `--selftest` construct a fixed 9-app pool so they are deterministic regardless of installed apps.
