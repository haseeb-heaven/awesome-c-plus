# snake benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary (`c+ build --release --sanitize=none`). The binary runs a fixed 1/60 s step loop of a deterministic input script through the full grid snake on a 24x16 board with the full software renderer (700x560 framebuffer: checkerboard, grid, snake sprites, food, HUD), with no window.

Run `python3 benchmarks/snake/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | State |
| ---: | ---: | ---: | ---: | --- |
| 300 | 0.214 | 4680.4 | `ec0c6886` | score=0, len=4 |
| 900 | 0.270 | 3703.1 | `ec0c6886` | score=0, len=4 |
| 1800 | 0.262 | 3823.7 | `ec0c6886` | score=0, len=4 |
| 3600 | 0.267 | 3751.1 | `ec0c6886` | score=0, len=4 |

The timing covers simulation + software rendering per frame. The input script is fixed, so the frame hash is identical across runs (asserted by `tests/snake/`). No external baseline is quoted: the games are interactive software-rendered demos with no headless mode to compare against; the numbers above are the C+ port's own measured cost.

