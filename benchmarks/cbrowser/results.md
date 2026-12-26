# cbrowser benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Run with `python3 benchmarks/cbrowser/bench.py` (AppKit + WKWebView build).

| Metric | Value |
| --- | --- |
| Release binary size (`bin/cbrowser`) | 196,328 bytes |
| `--selftest` (18 checks: URL rules, start page, bookmarks JSON, per-site zoom) | 106.8 ms |
| GUI cold start (launch → window on screen) | 2,998.1 ms |
| Idle CPU after page load (ps `%cpu`) | 0.0 % |
| Idle RSS (app process; WebKit content process is separate) | 26,672 KB |

Raw output:

```json
{
  "binary_bytes": 196328,
  "selftest_ms": 106.82,
  "gui_startup_ms": 2998.1,
  "idle_rss_kb": 26672,
  "idle_cpu_percent_ps": 0.0
}
```

Method: launch `cbrowser file://.../samples/home.html`, wait for the window via
the CoreGraphics window list and 5 s for WebKit to finish loading, then read
`ps -o %cpu=,rss=`. WebKit renders in its own WebContent process; the numbers
above are the app process only. The CBrowser UI now adds a home/reload-stop
toolbar, bookmarks bar backed by `bookmarks.json`, find-in-page bar, zoom
controls with per-site `zoom.json`, an error page and loading progress.

Compared with Red's published figures (2.97 MB download, ~30 MB idle memory,
0.0 % idle CPU), the C+ app is a single ~196 KB binary linked against the
system AppKit/WebKit frameworks and idles at 0.0 % CPU. The headless `--render`
path loads a local page through real WebKit (see `tests/cbrowser`).
