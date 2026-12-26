# retro-maze-3d benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary (`c+ build --release --sanitize=none`). The binary runs a fixed 1/60 s step loop of a deterministic input script through the full GameBoy-green first-person raycaster over the 32x32 maze with minimap, stamina bar, countdown HUD and title/ending screens (640x480 software framebuffer), with no window.

Run `python3 benchmarks/retro-maze-3d/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | State |
| ---: | ---: | ---: | ---: | --- |
| 300 | 0.285 | 3513.3 | `09d0ed08` | screen=2 |
| 900 | 0.322 | 3101.9 | `832cc989` | screen=2 |
| 1800 | 0.322 | 3106.9 | `11c81417` | screen=2 |
| 3600 | 0.288 | 3472.4 | `01dc79c2` | screen=3 |

The timing covers simulation + software rendering per frame. The input script is fixed, so the frame hash is identical across runs (asserted by `tests/retro-maze-3d/`). No external baseline is quoted: the games are interactive software-rendered demos with no headless mode to compare against; the numbers above are the C+ port's own measured cost.

