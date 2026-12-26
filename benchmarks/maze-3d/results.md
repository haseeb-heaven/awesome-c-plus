# maze-3d benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary (`c+ build --release --sanitize=none`). The binary runs a fixed 1/60 s step loop of a deterministic input script through the full first-person raycaster over the 16x16 maze (800x560 software framebuffer, textured walls, exit pillar, HUD), with no window.

Run `python3 benchmarks/maze-3d/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | State |
| ---: | ---: | ---: | ---: | --- |
| 300 | 0.165 | 6068.5 | `aaa333b4` | steps=260, won=0 |
| 900 | 0.366 | 2735.1 | `589e1b28` | steps=860, won=0 |
| 1800 | 0.342 | 2927.9 | `a270eb34` | steps=982, won=0 |
| 3600 | 0.290 | 3443.3 | `a270eb34` | steps=982, won=0 |

The timing covers simulation + software rendering per frame. The input script is fixed, so the frame hash is identical across runs (asserted by `tests/maze-3d/`). No external baseline is quoted: the games are interactive software-rendered demos with no headless mode to compare against; the numbers above are the C+ port's own measured cost.

