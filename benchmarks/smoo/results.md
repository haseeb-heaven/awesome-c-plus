# smoo benchmarks

Measured on **Apple Silicon MacBook Pro (M2, arm64, macOS 27)** with
`python3 benchmarks/smoo/bench.py` (raw numbers in `results.json`). The harness
generates a 500 KB and a 5 MB synthetic text document (~8.8k / 87.4k lines),
runs the release binary's headless benchmark (`--bench`) and UI-simulation
benchmark (`--bench-ui`), and times the real UI rendering the 5 MB file to a
PNG via `--screenshot` (software renderer, includes PNG encoding). The machine
was shared while measuring; numbers are the best of 3–5 rounds.

## Core buffer (`--bench`)

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Document size (bytes) | 500,270 | 5,000,261 |
| Lines | 8,795 | 87,403 |
| Open (load + piece table) | 0.60 ms | 5.67 ms |
| Insert per keystroke | 0.11 µs | 0.14 µs |
| Delete per keystroke | 0.80 µs | 0.37 µs |
| Find (count all + first hit) | 692 µs | 6.98 ms |
| Count matches (case-insensitive, cached buffer) | 1.34 ms | 14.14 ms |
| Undo all 256 grouped edits | 0.03 ms | 0.04 ms |
| 200 randomised line lookups (includes one index rebuild) | 0.82 ms | 8.61 ms |
| Resident memory (RSS) | 10.0 MB | 27.1 MB |

## Simulated per-frame UI work (`--bench-ui`)

This mirrors what the window draws each frame on the same files: copying and
syntax-classifying 45 visible rows, moving the caret through the line index,
a cached find query, and the status-bar statistics query.

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Visible rows + highlight per frame | 1.55 ms | 1.59 ms |
| Caret move through line index | 0.22 µs | 0.21 µs |
| Cached literal find | 0.72 ms | 7.31 ms |
| Initial document stats | 1.00 ms | 9.90 ms |

The status bar no longer recounts the document after every keystroke: lines,
words and characters are updated incrementally from the edited range, so the
per-keystroke stats cost is O(edited bytes) instead of O(document). The line
index is maintained incrementally for single-line edits and rebuilt lazily
after newline edits; rendering only touches the visible rows.

## UI, startup and binary

| Metric | Value |
| --- | ---: |
| Release binary size | 273 KiB (279,960 bytes) |
| Headless selftest | 11.9 ms median (146 checks) |
| 5 MB file: open → first frame → PNG write | 455.0 ms |

## Baseline comparison: Python match count on 5 MB

`bench.py` runs the same case-insensitive "count every occurrence of
`the piece` in the 5 MB document" workload in CPython 3 (lowercase copy +
`str.find` loop) and in smoo (`smoo_count_matches`), best of 5 runs each:

| Workload | Python 3 | C+ / smoo | Verdict |
| --- | ---: | ---: | --- |
| Count case-insensitive matches, 5 MB | 0.00570 s | 0.01382 s | C+ slower 2.4x |

This is an honest result: CPython's `bytes.lower()` and `str.find` are
vectorised C loops, while smoo builds a lowercase byte copy in portable C+
and scans it with `memchr`/`memcmp`. The cached document buffer means the
cost is only paid when the query or document changes.

## Compared to the previous smoo demo

The old smoo copied the whole document to a string on every frame, rebuilt the
line list by scanning the entire buffer per keystroke, and rendered only a
fixed 512-byte line buffer. On the same 5 MB file it was not usable for
editing; the current editor keeps per-keystroke work O(pieces) and per-frame
work O(visible rows), with a cached search buffer, incremental line index and
incremental stats.
