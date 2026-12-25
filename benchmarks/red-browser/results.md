# red-browser benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Run with `python3 benchmarks/red-browser/bench.py`.

| Metric | Value |
| --- | --- |
| Release binary size (`bin/red-browser`) | 78,760 bytes |
| `--selftest` (8 checks) | 5.59 ms |
| GUI cold start (launch → window on screen) | 357.3 ms |
| Idle CPU after page load (ps `%cpu`) | 0.0 % |
| Idle RSS | 112,864 KB |

Raw output:

```json
{
  "binary_bytes": 78760,
  "selftest_ms": 5.59,
  "gui_startup_ms": 357.3,
  "idle_rss_kb": 112864,
  "idle_cpu_percent_ps": 0.0
}
```

Method: launch `red-browser file://.../samples/home.html`, wait 5 s for WebKit to finish loading, then read `ps -o %cpu=,rss=`. Manual verification with `top -l 3 -pid <pid> -stats pid,cpu,mem` while the local page was idle showed 0.0% CPU on all three samples (29 MB footprint reported by top). WebKit's out-of-process web content runs in its own helper; the RSS above is the app process only.
