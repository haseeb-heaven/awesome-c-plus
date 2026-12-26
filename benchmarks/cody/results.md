# Cody benchmarks

Measured on **Apple Silicon MacBook Pro (M2, arm64, macOS 27)** with
`python3 benchmarks/cody/bench.py` (raw numbers in `results.json`). The harness
generates a 500 KB and a 5 MB synthetic text document (~8.8k / 87.4k lines),
runs the release binary's headless benchmark (`--bench`) and UI-simulation
benchmark (`--bench-ui`), and times the real UI rendering the 5 MB file to a
PNG via `--screenshot` (software renderer, includes PNG encoding). The machine
was shared while measuring; numbers are the best of 3–5 rounds. Refreshed
2026-12-26 for Cody (Modern C+ core with the code-editor helpers).

## Core buffer (`--bench`)

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Document size (bytes) | 500,270 | 5,000,261 |
| Lines | 8,795 | 87,403 |
| Open (load + piece table) | 0.57 ms | 5.48 ms |
| Insert per keystroke | 0.03 µs | 0.05 µs |
| Delete per keystroke | 0.10 µs | 0.06 µs |
| Find (count all + first hit) | 731 µs | 7.01 ms |
| Count matches (case-insensitive, cached buffer) | 0.72 ms | 7.16 ms |
| Undo all 256 grouped edits | 0.01 ms | 0.02 ms |
| 200 randomised line lookups (includes one index rebuild) | 0.25 ms | 2.70 ms |
| Resident memory (RSS) | 10.2 MB | 27.7 MB |

## Simulated per-frame UI work (`--bench-ui`)

This mirrors what the window draws each frame on the same files: copying and
syntax-classifying the visible rows, moving the caret through the line index,
a cached find query, and the status-bar statistics query.

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Visible rows + highlight per frame | 0.13 ms | 0.13 ms |
| Caret move through line index | < 0.01 µs | < 0.01 µs |
| Cached literal find | 0.71 ms | 6.79 ms |
| Initial document stats | 0.43 ms | 4.55 ms |

The status bar no longer recounts the document after every keystroke: lines,
words and characters are updated incrementally from the edited range, so the
per-keystroke stats cost is O(edited bytes) instead of O(document). The line
index is maintained incrementally for single-line edits and rebuilt lazily
after newline edits; rendering only touches the visible rows.

## UI, startup and binary

| Metric | Value |
| --- | ---: |
| Release binary size | 227 KiB (232,072 bytes) |
| Headless selftest | 10.2 ms median (162 checks) |
| 5 MB file: open → first frame → PNG write | 355.9 ms |

## Baseline comparison: Python match count on 5 MB

`bench.py` runs the same case-insensitive "count every occurrence of
`the piece` in the 5 MB document" workload in CPython 3 (lowercase copy +
`str.find` loop) and in Cody (`cody_count_matches`), best of 5 runs each:

| Workload | Python 3 | C+ / Cody | Verdict |
| --- | ---: | ---: | --- |
| Count case-insensitive matches, 5 MB | 0.00562 s | 0.00717 s | C+ slower 1.3x |

This is an honest result: CPython's `bytes.lower()` and `str.find` are
vectorised C loops, while Cody builds a lowercase byte copy in portable C+
and scans it with `memchr`/`memcmp`. The cached document buffer means the
cost is only paid when the query or document changes.

## Compared to a naive editor implementation

A naive editor copies the whole document to a string on every frame, rebuilds
the line list by scanning the entire buffer per keystroke, and renders only a
fixed 512-byte line buffer. On the same 5 MB file it is not usable for
editing; Cody keeps per-keystroke work O(pieces) and per-frame work
O(visible rows), with a cached search buffer, incremental line index and
incremental stats.
