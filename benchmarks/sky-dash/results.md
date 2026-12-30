# sky-dash benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary (`c+ --release --sanitize=none`), headless mode `--bench N`: fixed 1/60 s steps of the deterministic demo run (seed 909, the original's `--demo` autopilot: jumps gaps and lasers, slides under drones) with the full 960x540 software renderer (6 sky bands, 28 twinkling stars, the segmented sun, far/mid parallax skyline with lit windows, rooftops with neon trim, coins/shields/lasers/drones, scarf trail, hero, alpha particles and HUD), no window.

Run `python3 benchmarks/sky-dash/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | Score | Distance (m) | Coins |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 0.316 | 3164.3 | `c7b3db06` | 780 | 136.7 | 4 |
| 900 | 0.395 | 2530.1 | `c85cbcaa` | 2545 | 414.2 | 19 |
| 1800 | 0.316 | 3164.3 | `0fd1a497` | 5025 | 841.0 | 33 |
| 3600 | 0.416 | 2401.3 | `d07c46e7` | 10165 | 1733.9 | 60 |

The timing covers simulation + software rendering per frame. The deterministic run produces the same frame hash for the same seed and frame count (asserted by `tests/sky-dash/`). No external baseline is quoted: the Goose original renders batched quads through sokol_gfx in a window with no headless benchmark entry point, so the numbers above are the C+ port's own measured cost.

