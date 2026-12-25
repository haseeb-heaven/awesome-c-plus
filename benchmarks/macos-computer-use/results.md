# macos-computer-use benchmark results

Binary: `dist/macos-computer-use/macos-computer-use-macos-arm64` (release build).

| Operation | macos-computer-use (C+ release) | Baseline |
| --- | ---: | ---: |
| Binary size | 125,552 B (122.6 KiB) | — |
| Cold start `version` (median of 30) | 11.39 ms | python3 -c pass: 25.66 ms |
| Cold start `permissions --json` (median of 30) | 34.88 ms | — |
| `windows --json` (median of 20) | 83.51 ms | — |
| Clipboard set+get round-trip (median of 15) | 28.83 ms | pbpaste: 11.50 ms |
| Full-display screenshot (3360x2100, median of 5) | 416 ms · 6.9 MB PNG | screencapture -x: 313 ms |
| Type 110 chars into TextEdit (CGEvent unicode) | 351 ms (313 chars/s) | — |

Measured with `python3 benchmarks/macos-computer-use/bench.py` on Darwin arm64 (27.2.0), Python 3.15.3.

Notes:

- Timings are wall time of the full CLI process (spawn + framework load + work + exit).
- Clipboard and screenshot baselines are the macOS stock tools `pbpaste` and `screencapture -x`.
- Typing time includes the shim's 1.5 ms pacing delay between CGEvent keystrokes.
