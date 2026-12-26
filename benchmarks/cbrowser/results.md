# cbrowser benchmarks

Machine: Apple Silicon MacBook Pro (arm64), macOS 26/27, C+ 0.3.3-alpha.
Run with `python3 benchmarks/cbrowser/bench.py` (AppKit + WKWebView release build).

| Metric | Value |
| --- | --- |
| Release binary size (`bin/cbrowser`, same as `dist/cbrowser-macos-arm64`) | 393,400 bytes |
| `--selftest` (39 checks: URL rules, search-engine setting, start page, bookmarks, per-site zoom, settings, history, session, downloads) | 20.1 ms (median of 3) |
| Headless WebKit render of `samples/home.html` (title + text, median of 3) | 276.1 ms |
| Idle CPU after page load (ps `%cpu`) | 0.0 % |
| Idle RSS (app process; WebKit content process is separate) | 115,504 KB |
| GUI cold start (launch → window on screen) | not measured this run — see note |

Raw output from the run above:

```json
{
  "binary_bytes": 393400,
  "selftest_ms": 20.12,
  "selftest_checks": 39,
  "render_home_ms_median": 276.14,
  "gui_startup_ms": null,
  "idle_rss_kb": 115504,
  "idle_cpu_percent_ps": 0.0
}
```

Method: `bench.py` measures the release binary size, runs `--selftest` three
times and takes the median, runs `--render` on the local sample page three
times and takes the median, then launches `cbrowser file://.../samples/home.html`
and reads `ps -o %cpu=,rss=`. WebKit renders in its own WebContent process; the
RSS above is the app process only. The in-process engine autotest
(`--engine-autotest`, 37 checks against a local HTTP/HTTPS test server
including TLS override) is exercised by the pytest suite rather than timed
here because it includes deliberate multi-second waits (download cancel,
TLS interstitial).

GUI startup note: the build machine's display was locked during this run, so
the window list helper used by `bench.py` returned nothing and the cold-start
figure is `null`. Earlier runs on the same hardware measured a cold start of
about 3.0 s including WebKit's first WebContent launch, and the repository's
comparison measurement (`benchmarks/compare/desktop-games.md`) recorded
CBrowser at 169.98 ms vs a Swift 6.4 AppKit + WKWebView baseline at 265.40 ms
(1.56x faster) for launch → ready on the pre-existing feature set.

Compared with Red's published figures (2.97 MB download, ~30 MB idle memory,
0.0 % idle CPU), the C+ app is a single ~393 KB binary linked against the
system AppKit/WebKit frameworks and idles at 0.0 % CPU. The binary grew from
196 KB to 393 KB with the production feature set (downloads, history,
settings, session restore, private windows, error pages and dialogs);
headless `--render` and the full engine autotest still load real pages through
WebKit (see `tests/cbrowser`).
