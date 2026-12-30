# super-goose benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary (`c+ --release --sanitize=none`), headless mode `--bench N`: fixed 1/60 s steps of the deterministic demo run (seed 2026, the original's `--demo` controller: runs right, jumps pipes/pits/foes, bonks blocks) with the full 960x540 software renderer (per-world 3-band sky, parallax clouds/hills, 112x15 tilemap with textured tiles, lava, castle, feather, patrolling foes, the multi-quad Super Goose, popups, particles and HUD), no window.

Run `python3 benchmarks/super-goose/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | Score | Coins | World |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 0.085 | 11718.8 | `bf562369` | 1350 | 8 | 1 |
| 900 | 0.106 | 9390.5 | `883df279` | 4475 | 14 | 1 |
| 1800 | 0.121 | 8286.9 | `542ea785` | 5675 | 19 | 2 |
| 3600 | 0.175 | 5698.7 | `e72089e1` | 12320 | 31 | 4 |

The timing covers simulation + software rendering per frame. The deterministic run produces the same frame hash for the same seed and frame count and the demo AI progresses through the worlds (see `tests/super-goose/`, which also drives the save/resume path headlessly). No external baseline is quoted: the Goose original renders through sokol_gfx in a window without a headless benchmark entry point, so the numbers above are the C+ port's own measured cost.

