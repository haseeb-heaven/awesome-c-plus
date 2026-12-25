# red-browser benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Run with `python3 benchmarks/red-browser/bench.py` (AppKit + WKWebView build).

| Metric | Value |
| --- | --- |
| Release binary size (`bin/red-browser`) | 151,832 bytes |
| `--selftest` (8 checks) | 27.5 ms (first launch after build; ~3 ms warm) |
| GUI cold start (launch → window on screen) | 794.1 ms |
| Idle CPU after page load (ps `%cpu`) | 0.0 % |
| Idle RSS (app process; WebKit content process is separate) | 85,520 KB |

Raw output:

```json
{
  "binary_bytes": 151832,
  "selftest_ms": 27.51,
  "gui_startup_ms": 794.1,
  "idle_rss_kb": 85520,
  "idle_cpu_percent_ps": 0.0
}
```

Method: launch `red-browser file://.../samples/home.html`, wait 5 s for WebKit to
finish loading, then read `ps -o %cpu=,rss=`. WebKit renders in its own
WebContent process; the numbers above are the app process only.

Compared with Red's published figures (2.97 MB download, ~30 MB idle memory,
0.0 % idle CPU), the C+ app is a single ~150 KB binary linked against the
system AppKit/WebKit frameworks, idles at 0.0 % CPU, and its process RSS is
larger than Red's because two live WKWebView instances + a tab strip are kept
in-process. The headless `--render` path loads a local page through real
WebKit (see `tests/red-browser`).
