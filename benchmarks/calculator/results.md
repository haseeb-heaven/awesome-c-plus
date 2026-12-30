# calculator benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`build.sh`, Modern C+ 0.4.0-alpha, SDL3). `--bench N` renders N full
frames with the SDL dummy video driver and vsync disabled, timing start-to-exit
around the whole frame loop (layout, rounded-rect buttons, glyph atlas draw).
Run `python3 benchmarks/calculator/bench.py` to reproduce.

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 73.7 ms | 0.614 ms | 1629 |
| 300 | 185.7 ms | 0.619 ms | 1616 |
| 600 | 339.7 ms | 0.566 ms | 1767 |

The software-drawn frame (360×480 logical, 4×5 button grid, 2 text sizes)
costs about 0.6 ms of CPU, so the UI is comfortably inside a 60–120 Hz vsync
budget. Release binary: 284 KB, no runtime dependencies beyond SDL3.

No external baseline is quoted: the Goose original needs the Goose toolchain
and a prebuilt binary is not published in the source repository (Goose has no
comparable headless benchmark mode), so the numbers above are the project's own
measured cost.
