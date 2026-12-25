# last-drop benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`c+ build --release`), headless mode `--bench N`: fixed 1/60 s steps, the
deterministic bot playing the real loop (slingshot pull and on-beat release,
kills spilling into the flood heightfield, surge, bosses) with the full 960x600
software z-buffered 3D renderer + HUD and no window.
Run `python3 benchmarks/last-drop/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash |
| ---: | ---: | ---: | --- |
| 300 | 11.18 | 89.4 | `cb31a97b` |
| 600 | 12.20 | 82.0 | `c3b18bb3` |
| 1200 | 10.93 | 91.5 | `06a3f760` |

Frame cost is dominated by the floor/blood mesh (36x36 quads, each vertex
shaded from a real heightfield normal sampled 4 times around the point) plus the
z-buffered triangle rasteriser for the drop, mobs, bosses, particles and HUD.
The frame hashes differ between row lengths because the bot is mid-game at each
length; rerunning a row reproduces its hash byte for byte.

For reference, the original is a 52 KB WebGL2 page + 44 KB wasm module; this is
a CPU software renderer plus SDL3/miniaudio in a native Modern C+ binary.
