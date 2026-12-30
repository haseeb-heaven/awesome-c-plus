# pixel-studio benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`build.sh`, Modern C+ 0.4.0-alpha, SDL3). `--bench N` renders N full
frames — top bar, tool rail, 16×16 pixel canvas with checkerboard/grid
overlays, live 1:1 preview, 16-colour palette and RGB sliders — with the SDL
dummy video driver and vsync disabled. Run
`python3 benchmarks/pixel-studio/bench.py` to reproduce.

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 247.0 ms | 2.058 ms | 486 |
| 300 | 570.4 ms | 1.901 ms | 526 |
| 600 | 1194.8 ms | 1.991 ms | 502 |

The 980×640 frame costs about 2.0 ms of CPU in software rendering: the canvas
issues 256 cell fills, 256 grid-line outlines (4 thin fills each) and 256
preview fills on top of the three pane frames, the palette and the sliders —
roughly 2.5× the cost of the 420×520 pomodoro frame. The release binary is
301 KB.

No external baseline is quoted: the Goose original needs the Goose toolchain
and a prebuilt binary is not published in its source repository, so the
numbers above are the project's own measured cost.
