# maze-3d

First-person 3D maze in Modern C+: walk a 16x16 walled maze from the top-left
corner to the green exit pillar. WASD/arrows walk and turn, R restarts.

![maze-3d gameplay](../../docs/screenshots/maze-3d/gameplay.png)

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window) | `./build.sh` | `./bin/maze-3d` |
| Browser (WebAssembly) | `web/build-wasm.sh` | `web/index.html?app=maze-3d` |
| Windows | `./build.ps1` (SDL3_DIR required; not run on Windows here) | `bin\maze-3d.exe` |

The maze layout, movement rules, collision and a software raycaster live in
`src/game.hp`, shared by the native window and the WASM build
(`src/core.cp` + `wasm/maze3d_wasm.cp`). The browser build supports touch
swipes / on-screen D-pad and plays step and exit tones through WebAudio
(`cp_sound` events).

## Headless modes

```sh
./bin/maze-3d --selftest          # 10 deterministic checks (rules, collision, exit, render)
./bin/maze-3d --bench 3600        # scripted software-render benchmark (JSON row)
./bin/maze-3d --shot out.ppm --frames 100 --held 1   # capture a PPM frame
```

## Tests

```sh
python3 -m pytest tests/maze-3d -q
# or: python3 -m unittest tests/maze-3d/test_maze3d.py -v
```

End-to-end tests build the binary if needed and cover the selftest, benchmark JSON,
determinism, PPM capture and the macOS release binary (`dist/maze-3d-macos-arm64`).

## Benchmark

| Frames | ms / frame | Frames per second | Frame hash |
| ---: | ---: | ---: | ---: |
| 300 | 0.165 | 6068.5 | `aaa333b4` |
| 900 | 0.366 | 2735.1 | `589e1b28` |
| 1800 | 0.342 | 2927.9 | `a270eb34` |
| 3600 | 0.290 | 3443.3 | `a270eb34` |

Full numbers and method in [benchmarks/maze-3d/results.md](../../benchmarks/maze-3d/results.md)
(reproduce with `python3 benchmarks/maze-3d/bench.py`).

Screenshots: [start](../../docs/screenshots/maze-3d/start.png), [gameplay](../../docs/screenshots/maze-3d/gameplay.png), [turn](../../docs/screenshots/maze-3d/turn.png), browser build [maze3d-wasm.png](maze3d-wasm.png).
