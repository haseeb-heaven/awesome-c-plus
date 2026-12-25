# catatui benchmark results

Measured on this machine: arm, macOS 27.2.1, C+ 0.3.3-alpha release build.

Each run renders 2000 simulated dashboard frames at the given terminal size into the flat cell arena. **diff** is the ANSI diff writer (only changed cells are emitted, what the live demo uses); **full** is the naive baseline that re-emits every cell each frame.

| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 2000 | 2120.0 | 1702.8 | 1.25x | 516 | 5454 | 0.095 |
| 120x40 | 2000 | 1091.5 | 740.0 | 1.48x | 602 | 10682 | 0.056 |
| 200x60 | 2000 | 445.7 | 311.7 | 1.43x | 621 | 21215 | 0.029 |

Reproduce with `python3 benchmarks/catatui/bench.py --write`.
