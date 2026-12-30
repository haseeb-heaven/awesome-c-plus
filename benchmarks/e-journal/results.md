# e-journal benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`build.sh`, Modern C+ 0.4.0-alpha, SDL3). `--bench N` renders N full
1020×660 frames of the demo journal — top bar, tag pills, four entry cards,
title/tags fields, multi-line body editor and action buttons — with the SDL
dummy video driver and vsync disabled. Run `python3 benchmarks/e-journal/bench.py`
to reproduce.

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 276.3 ms | 2.302 ms | 434 |
| 300 | 712.8 ms | 2.376 ms | 421 |
| 600 | 1656.4 ms | 2.761 ms | 362 |

The 1020×660 frame costs about 2.3–2.8 ms of CPU across four font sizes, ~20
rounded buttons and the multi-line editor; 318 KB release binary. A keypress
only repaints the next frame, so typing latency is bounded by this frame cost
(> 350 fps headless).

No external baseline is quoted: the Goose original needs the Goose toolchain
and a prebuilt binary is not published in the source repository, so the
numbers above are the project's own measured cost.
