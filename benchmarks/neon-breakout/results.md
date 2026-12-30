# neon-breakout benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary (`c+ --release --sanitize=none`), headless mode `--bench N`: fixed 1/60 s steps of the deterministic demo game (seed 777: the pre-cleared pocket + aimed ball of the original's `--demo`, the AI paddle tracking the ball) with the full 800x600 software renderer (background grid, arena walls, 6x10 bricks with rims, alpha-blended sparks, 10-frame ball trail, paddle and HUD), no window.

Run `python3 benchmarks/neon-breakout/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | Score | Level | Bricks left |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 0.832 | 1202.3 | `58794a57` | 950 | 1 | 49 |
| 900 | 0.631 | 1585.2 | `1e4c5ae6` | 1200 | 1 | 46 |
| 1800 | 0.597 | 1673.9 | `52fb3b6f` | 1250 | 1 | 45 |
| 3600 | 0.201 | 4981.9 | `74cffd0c` | 1250 | 1 | 45 |

The timing covers simulation + software rendering per frame. The demo script is fixed, so the frame hash is identical across runs of the same frame count (asserted by `tests/neon-breakout/`). No external baseline is quoted: the Goose original is a GPU (sokol_gfx) window app whose `--screenshot` path captures after a windowed loop and ships no headless benchmark mode or prebuilt binary in the source repository, so the numbers above are the C+ port's own measured cost.

