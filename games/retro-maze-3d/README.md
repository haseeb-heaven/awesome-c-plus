# retro-maze-3d

GameBoy-green first-person maze in Modern C+: a software-rendered port of the
C+ raylib Retro Maze 3D demo (GGJ 2021, Ramon Santamaria, zlib licence).

Title menu → 32x32 maze → ending. W/S walk, A/D strafe, arrows turn, M toggles
the minimap, R restarts the run. The run has a 300 s countdown and a stamina
bar that drains while moving; reach the blinking exit beacon at cell (19,9).

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window) | `./build.sh` | `./bin/retro-maze-3d` |
| Browser (WebAssembly) | `web/build-wasm.sh` | `web/index.html?app=retro-maze-3d` |

The maze layout, movement rules, screen state machine and raycaster live in
`src/game.hp`, shared by the native window and the WASM build
(`src/core.cp` + `wasm/retromaze_wasm.cp`). The browser build supports touch
controls and synthesised step/menu/ending tones through WebAudio.
