# formula-cplus benchmark results

Measured on this Apple Silicon MacBook Pro (macOS 26/27, arm64) with the release
binary (`c+ build --release`), headless mode `--bench N --circuit 0`:
20-car SoA physics (1/60 s fixed step) + full 960x600 top-down track render
per frame, no window. Reproduce with `python3 benchmarks/formula-cplus/bench.py`.

| Frames | ms / frame | Frames per second | Car-steps / second |
| ---: | ---: | ---: | ---: |
| 300 | 3.89 | 257 | 5.14M |
| 600 | 3.47 | 289 | 5.77M |
| 1200 | 3.33 | 300 | 6.00M |

The physics step itself is tiny; most of the frame is filling the ~490 track
quads (asphalt + two kerbs) and the 20 car sprites into the 960x600 software
framebuffer.
