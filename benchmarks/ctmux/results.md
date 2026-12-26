# ctmux benchmark results

Machine: Darwin 27.2.0 arm64 (Apple Silicon MacBook Pro).

Measured with `python3 benchmarks/ctmux/bench.py --write`.

| Metric | Measured | Baseline |
| --- | --- | --- |
| VT emulator, plain text | 3.3 MB/s | — |
| VT emulator, ANSI-heavy output | 3.1 MB/s | — |
| Frame render + ANSI emit, 80×24 | 1351 fps (3988 B/frame) | — |
| Frame render + ANSI emit, 160×48 | 244 fps (11792 B/frame) | — |
| Scrollback search (2000-line history) | 42.0 µs/query (500 hits) | — |
| `capture-screen` CLI round trip | 6.52 ms | tmux `capture-pane` 9.85 ms |
| `new-session -d` | 7.53 ms | tmux `new-session -d` 11.65 ms |

Notes:

- `tmux capture-pane` and ctmux `capture-screen` are both measured as a full CLI
  invocation (process start + socket connect + render), so the numbers include
  process startup on both sides.
- The emulator throughput feeds generated terminal output through the VT parser and
  screen model; the frame rate builds a composited two-pane frame and serialises it
  to ANSI at the given geometry.
- The scrollback search runs 500 case-insensitive substring queries over a
  2000-line ring.
