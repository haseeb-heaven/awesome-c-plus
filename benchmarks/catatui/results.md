# catatui benchmark results

Measured on this machine: arm, macOS 27.2.1, C+ 0.3.3-alpha release build.

Each run renders 2000 simulated dashboard frames at the given terminal size into the flat cell arena. **diff** is the ANSI diff writer (only changed cells are emitted, what the live demo uses); **full** is the naive baseline that re-emits every cell each frame.

| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 2000 | 4079.3 | 3061.6 | 1.33x | 555 | 5438 | 0.102 |
| 120x40 | 2000 | 1537.6 | 878.1 | 1.75x | 678 | 10748 | 0.063 |
| 200x60 | 2000 | 415.6 | 356.0 | 1.17x | 748 | 21284 | 0.035 |

Reproduce with `python3 benchmarks/catatui/bench.py --write`.
