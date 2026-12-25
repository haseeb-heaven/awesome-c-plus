# batatui benchmark results

Measured on this machine: arm, macOS 27.2.1, C+ 0.3.3-alpha release build.

Each run renders 2000 simulated dashboard frames at the given terminal size into the flat cell arena. **diff** is the ANSI diff writer (only changed cells are emitted, what the live demo uses); **full** is the naive baseline that re-emits every cell each frame.

| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 2000 | 6137.2 | 4626.7 | 1.33x | 516 | 5454 | 0.095 |
| 120x40 | 2000 | 2692.5 | 2309.6 | 1.17x | 602 | 10682 | 0.056 |
| 200x60 | 2000 | 1263.8 | 982.2 | 1.29x | 621 | 21215 | 0.029 |

Reproduce with `python3 benchmarks/batatui/bench.py --write`.
