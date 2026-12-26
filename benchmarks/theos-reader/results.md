# theos-reader benchmarks

Machine: Apple MacBook Pro (Apple Silicon, arm64), macOS 27.2.1, C+ 0.3.3-alpha.
Run with `python3 benchmarks/theos-reader/bench.py` (it generates a 2.2 MB
benchmark book in a temp directory; no network).

Samples:
* `apps/theos-reader/samples/sample.txt` — 223,966 bytes, 1,439 lines, 49 headings (25 chapters + 24 notes).
* generated `big-book.txt` — 2,207,056 bytes, 30,502 lines, 251 headings.
* GUI binary: 227,584 bytes (`bin/theos-reader`, release build).

| Metric | C+ | Python baseline (`theos_reader_py.py`) | Verdict |
| --- | --- | --- | --- |
| Open + index the 2.2 MB book (CLI wall time, median of 5) | 13.93 ms | 31.59 ms | C+ faster 2.3x |
| Layout 42 rows/frame, 20,000 frames (avg) | 2.134 µs | 6.377 µs | C+ faster 3.0x |
| Layout p50 / p95 / max | 2.020 / 2.590 / 4.970 µs | 5.671 / 10.678 / 17.275 µs | C+ faster 3.0x (avg) |
| Layout throughput | 19,677,661 rows/s | 6,586,021 rows/s | C+ faster 3.0x |
| Open + index the 224 KB sample (CLI median of 5) | 9.59 ms | — | — |
| Wrap index + page count (2.2 MB book, 100 cols, 42 rows/page) | 15.99 ms | — | — |
| Page jump to page 500 (process start + wrapped page fetch) | 16.31 ms | — | — |
| In-document search over the 2.2 MB book (15,000 matching lines) | 52.33 ms | — | — |
| Peak RSS for `--stats` on the 2.2 MB book | 10.3 MB (10,321,920 bytes) | — | — |
| GUI first rendered frame (launch → BMP capture) | 311.9 ms | — | — |
| Idle RSS / CPU (sample open, 1.5 s settle) | 84,240 KB / 1.8 % | — | — |
| Release binary | 227,584 bytes | — | — |

The 2.2 MB book with 100-column wrapping produces 45,502 rows → 1,084 pages
(`--page-size 42`).

Raw output:

```text
frames=20000 rows_per_frame=42 avg_us=2.134 p50_us=2.020 p95_us=2.590 max_us=4.970 rows_per_sec=19677661.2
Python baseline: frames=20000 rows_per_frame=42 avg_us=6.377 p50_us=5.671 p95_us=10.678 max_us=17.275 rows_per_sec=6586021.0
big book: 2207056 bytes, 30502 lines, 251 chapters
big --pages --page-size 42 --page-cols 100 -> pages=1084 total_rows=45502
big --page 500 ... header: page=500/1084 rows=20959-21000 total_rows=45502
big --search "reader book page" -> matches=15000
```

## Notes

* The baseline is `benchmarks/compare/baselines/theos_reader_py.py`, a Python
  mmap-free reader that builds the same line index and lays out the same 42
  rows per frame. The original **Theos Study Bible** is a Swift iOS app and is
  not runnable headlessly on this machine, so this algorithm-equivalent
  Python reader is the measured comparison (and the verdict reads only
  "C+ faster"/"C+ slower"").
* Frame measurement batches 100 frames per clock sample to get
  sub-microsecond resolution (the host clock ticks at 1 µs). Each frame resets
  the arena, lays out 42 rows and touches every row (`len + style`) so the
  work cannot be optimized away. Throughput uses the measured batch sum.
* CLI timings include full process start-up (`--stats` / `--page` are
  one-shot invocations); in-process open/index is faster. The selftest checks
  the arena allocation count stays constant across frames.
* `idle_cpu_percent` is sampled by `ps` over the 1.5 s window while the SDL3
  window is open and repainting at ~60 fps; the GUI has no idle repaint
  throttle yet.
* `winid`/`screencapture` window discovery returned no window on the benchmark
  machine (no Screen Recording permission for the terminal session), so the
  GUI timing uses the built-in `--gui-shot` capture path instead.
* Peak RSS comes from `/usr/bin/time -l` ("maximum resident set size", which
  macOS reports in bytes); converted to MB by dividing by 1,048,576.
