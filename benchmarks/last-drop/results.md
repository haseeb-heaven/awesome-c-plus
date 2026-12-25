# last-drop benchmark results

Measured on this Apple Silicon MacBook Pro (macOS 26/27, arm64) with the release
binary (`c+ build --release`), headless mode `--bench N` (fixed-step simulation,
bot input, full 960x600 software raycaster render, no window).
Run `python3 benchmarks/last-drop/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Notes |
| ---: | ---: | ---: | --- |
| 300 | 5.16 | 194 | WARDEN fight, few active projectiles |
| 600 | 6.35 | 158 | radial rings + particles in flight |
| 1200 | 7.05 | 142 | boss transitions, many sprites sorted per frame |

Frame cost grows with the number of live projectiles/particles because every
sprite is depth-sorted and depth-tested per column; the wall pass alone is
constant at 960 columns x 600 rows.
