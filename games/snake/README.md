# snake

Classic snake in Modern C+: eat the food, grow, avoid the walls and your own
tail. Arrows/WASD steer, P pauses, R restarts.

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window) | `./build.sh` | `./bin/snake` |
| Browser (WebAssembly) | `web/build-wasm.sh` | `web/index.html?app=snake` |

The rules and software renderer live in `src/game.hp`, shared by the native
window and the WASM build (`src/core.cp` + `wasm/snake_wasm.cp`). The browser
build adds swipe/touch steering and synthesised eat/crash tones through
WebAudio (`cp_sound` events). The native window is silent to keep its deps to
SDL3 only.
