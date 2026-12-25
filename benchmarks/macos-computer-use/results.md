# macos-computer-use benchmark results

Binary: `dist/macos-computer-use-macos-arm64` (release build).

| Operation | macos-computer-use (C+ release) | Baseline |
| --- | ---: | ---: |
| Binary size | 366,528 B (357.9 KiB) | — |
| Cold start `version` (median of 30) | 4.26 ms | python3 -c pass: 30.59 ms |
| Cold start `permissions --json` (median of 30) | 26.44 ms | — |
| `windows --json` (median of 20) | 64.29 ms | — |
| Clipboard set+get round-trip (median of 15) | 17.32 ms | pbpaste: 9.17 ms |
| Full-display screenshot (3360x2100, median of 5) | 475 ms · 10.9 MB PNG | screencapture -x: 428 ms |
| Type 110 chars into TextEdit (CGEvent unicode) | 285 ms (386 chars/s) | — |

Measured with `python3 benchmarks/macos-computer-use/bench.py` on Darwin arm64 (27.2.0), Python 3.15.3.

Notes:

- Timings are wall time of the full CLI process (spawn + framework load + work + exit).
- Clipboard and screenshot baselines are the macOS stock tools `pbpaste` and `screencapture -x`.
- Typing time includes the shim's 1.5 ms pacing delay between CGEvent keystrokes.
