# voxel-runner benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release binary (`c+ build --release --sanitize=none`). Each frame steps the deterministic autopilot demo at a fixed 1/60 s, rebuilds the single batched box mesh (highway, scrolling lane stripes, skyline towers, obstacles, hover craft), uploads it once and draws it with the OpenGL 3.3 core pipeline (directional + hemisphere lighting, distance fog) plus the alpha-blended HUD overlay, in a hidden 960x600 SDL3 window with vsync off.

Run `python3 benchmarks/voxel-runner/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | Score | Vertices | Indices |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 1.023 | 977.5 | `7b334814` | 301 | 2496 | 3744 |
| 900 | 0.928 | 1077.9 | `fd260856` | 1145 | 2256 | 3384 |
| 1800 | 0.741 | 1349.3 | `792dbc3d` | 2048 | 2112 | 3168 |
| 3600 | 0.734 | 1363.1 | `dd5dd46c` | 3307 | 2112 | 3168 |

The timing covers simulation + mesh generation + GPU upload + one indexed draw + HUD upload/draw + `glFinish()` per frame; the one-off `glReadPixels` hash happens after the timed loop. The input script is fixed, so the frame hash is identical across runs (asserted by `tests/voxel-runner/`). No external baseline is quoted: the Goose original is an interactive vsync-locked GPU window with no headless benchmark mode, so only the C+ port's own measured cost is reported here.

