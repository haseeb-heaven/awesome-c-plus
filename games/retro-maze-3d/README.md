# retro-maze-3d

GameBoy-green first-person maze in Modern C+: a software-rendered port of the
C+ raylib Retro Maze 3D demo (GGJ 2021, Ramon Santamaria, zlib licence).

Title menu -> 32x32 maze -> ending. W/S walk, A/D strafe, arrows turn, M toggles
the minimap, R restarts the run. The run has a 300 s countdown and a stamina
bar that drains while moving; reach the blinking exit beacon at cell (19,9).

![retro-maze-3d gameplay](../../docs/screenshots/retro-maze-3d/gameplay.png)

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window) | `./build.sh` | `./bin/retro-maze-3d` |
| Browser (WebAssembly) | `web/build-wasm.sh` | `web/index.html?app=retro-maze-3d` |
| Windows | `./build.ps1` (SDL3_DIR required; not run on Windows here) | `bin\retro-maze-3d.exe` |

The maze layout, movement rules, screen state machine and raycaster live in
`src/game.hp`, shared by the native window and the WASM build
(`src/core.cp` + `wasm/retromaze_wasm.cp`). The browser build supports touch
controls and synthesised step/menu/ending tones through WebAudio.

## Headless modes

```sh
./bin/retro-maze-3d --selftest     # 16 deterministic checks (menus, movement, stamina, exit, timer)
./bin/retro-maze-3d --bench 3600   # scripted software-render benchmark (JSON row)
./bin/retro-maze-3d --shot out.ppm --press 8388608 --frames 80 --held 16   # capture a PPM frame
```

## Tests

```sh
python3 -m pytest tests/retro-maze-3d -q
# or: python3 -m unittest tests/retro-maze-3d/test_retromaze3d.py -v
```

End-to-end tests build the binary if needed and cover the selftest, benchmark JSON,
determinism, PPM capture and the macOS release binary (`dist/retro-maze-3d-macos-arm64`).

## Benchmark

| Frames | ms / frame | Frames per second | Frame hash |
| ---: | ---: | ---: | ---: |
| 300 | 0.285 | 3513.3 | `09d0ed08` |
| 900 | 0.322 | 3101.9 | `832cc989` |
| 1800 | 0.322 | 3106.9 | `11c81417` |
| 3600 | 0.288 | 3472.4 | `01dc79c2` |

Full numbers and method in [benchmarks/retro-maze-3d/results.md](../../benchmarks/retro-maze-3d/results.md)
(reproduce with `python3 benchmarks/retro-maze-3d/bench.py`).

Screenshots: [title](../../docs/screenshots/retro-maze-3d/title.png), [gameplay](../../docs/screenshots/retro-maze-3d/gameplay.png), browser build [retro-maze-wasm.png](retro-maze-wasm.png).
