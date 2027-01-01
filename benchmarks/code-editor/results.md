# code-editor benchmarks

Measured on **Apple Silicon MacBook Pro (arm64, macOS)** with
`python3 benchmarks/code-editor/bench.py` (raw numbers in `results.json`).
The harness generates synthetic 500 KB and 5 MB C+ documents (8,829 / 88,277
lines), runs the release binary's headless core benchmark (`--bench <kb>`),
times the `--selftest` run, and compares the 5 MB match count with a CPython 3
reference (`str.lower()` + `str.count`). Numbers are the best of 3 rounds; the
machine was shared while measuring. Refreshed 2027-01-01 (c+ 0.4.0-alpha).

## Shared core (`--bench`)

The same `TextBuffer`, `UndoHistory`, `TextSearch` and `SyntaxHighlighter`
classes drive the native GTK4 window (through `--smoke`/the editor) and the
WebAssembly build (`web/wasm/code-editor.wasm`).

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Document size (bytes) | 652,162 | 6,609,590 |
| Lines | 8,829 | 88,277 |
| Open (text load + line index) | 0.11 ms | 1.18 ms |
| Insert per keystroke | 6.5 µs | 78.0 µs |
| Erase per keystroke | 6.4 µs | 91.9 µs |
| Literal find (worst case: last line) | 804 µs | 8.13 ms |
| Count matches (case-insensitive) | 0.52 ms | 5.12 ms |
| Replace all (100 KB slice, one undo entry per match) | 2.42 ms | 2.41 ms |
| Syntax highlight whole document (C+ classifier) | 19.2 ms | 189 ms |
| Line/column lookup (cached line index, binary search) | 0.05 µs | 0.08 µs |
| Render frame, 40 rows copied + classified | 0.08 ms | 0.08 ms |

Notes:

- The line index is built lazily and invalidated by edits; line/column lookups
  are a binary search over it, so they stay under 0.1 µs at 5 MB.
- Insert and erase on a flat buffer move the tail (`memmove`), which is why a
  5 MB keystroke costs ~80 µs while a 500 KB keystroke costs ~6 µs. Rendering,
  highlighting the visible rows and all lookups are independent of file size.
- Replace-all is measured on a 100 KB slice: one undo entry is recorded per
  replaced span, so the work grows with the number of matches.

## UI, startup and binary

| Metric | Value |
| --- | ---: |
| Release binary size (`dist/code-editor-macos-arm64`) | 209,368 bytes (204 KiB) |
| WebAssembly module (`web/wasm/code-editor.wasm`) | 38,107 bytes (37 KiB) |
| Headless selftest (`--selftest`, 59 checks) | 28.1 ms median |
| Whole GTK4 window smoke (`--smoke`, 2 screenshots) | ~4.5 s including window creation, dialogs-free session and PNG encode |

## Baseline comparison: 5 MB match count

`bench.py` counts every occurrence of `the quick` in the same 5 MB document in
CPython 3 (`text.lower().count(...)`) and in the C+ core
(`TextSearch::count`), best of 5 runs each:

| Workload | Python 3 | C+ core | Verdict |
| --- | ---: | ---: | --- |
| Case-insensitive match count, 5 MB | 5.20 ms | 5.12 ms | C+ faster 1.02x (parity) |

Python's `str.count` is a tuned C loop over bytes, so parity with a hand-written
C+ `strlen`+compare loop is the expected outcome: the C+ core matches the CPython
baseline within measurement noise while doing the comparison itself (no
lowercased copy of the 5 MB document, so no extra 5 MB allocation).
