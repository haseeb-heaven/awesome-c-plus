# pacman

Arcade Pac-Man in Modern C+: a 28×31 maze with 244 pellets, four power
pellets, and four ghosts (Blinky, Pinky, Inky, Clyde) using the classic chase
targets, scatter/chase phases, frightened mode, lives and levels.

Arrows/WASD turn (Pac-Man reverses immediately), P pauses, R restarts.

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window) | `./build.sh` | `./bin/pacman` |
| Browser (WebAssembly) | `web/build-wasm.sh` | `web/index.html?app=pacman` |

The maze, ghost AI, scoring and a software renderer live in `src/game.hp`,
shared by the native window and the WASM build (`src/core.cp` +
`wasm/pacman_wasm.cp`). The browser build adds touch swipes/D-pad and
WebAudio pellet, power, ghost-eat, death and level-clear tones.
