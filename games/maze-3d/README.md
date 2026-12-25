# maze-3d

First-person 3D maze in Modern C+: walk a 16x16 walled maze from the top-left
corner to the green exit pillar. WASD/arrows walk and turn, R restarts.

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window) | `./build.sh` | `./bin/maze-3d` |
| Browser (WebAssembly) | `web/build-wasm.sh` | `web/index.html?app=maze-3d` |

The maze layout, movement rules, collision and a software raycaster live in
`src/game.hp`, shared by the native window and the WASM build
(`src/core.cp` + `wasm/maze3d_wasm.cp`). The browser build supports touch
swipes / on-screen D-pad and plays step and exit tones through WebAudio
(`cp_sound` events).
