# snake

Classic snake in Modern C+: eat the food, grow, avoid the walls and your own
tail. Arrows/WASD steer, P pauses, R restarts.

![snake gameplay](../../docs/screenshots/snake/gameplay.png)

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window) | `./build.sh` | `./bin/snake` |
| Browser (WebAssembly) | `web/build-wasm.sh` | `web/index.html?app=snake` |
| Windows | `./build.ps1` (SDL3_DIR required; not run on Windows here) | `bin\snake.exe` |

The rules and software renderer live in `src/game.hp`, shared by the native
window and the WASM build (`src/core.cp` + `wasm/snake_wasm.cp`). The browser
build adds swipe/touch steering and synthesised eat/crash tones through
WebAudio (`cp_sound` events). The native window is silent to keep its deps to
SDL3 only.

## Headless modes

```sh
./bin/snake --selftest          # 12 deterministic checks (movement, steering, food, crash, pause)
./bin/snake --bench 3600        # scripted software-render benchmark (JSON row)
./bin/snake --shot out.ppm --frames 120   # capture a PPM frame
```

## Tests

```sh
python3 -m pytest tests/snake -q
# or: python3 -m unittest tests/snake/test_snake.py -v
```

End-to-end tests build the binary if needed and cover the selftest, benchmark JSON,
determinism, PPM capture and the macOS release binary (`dist/snake-macos-arm64`).

## Benchmark

| Frames | ms / frame | Frames per second | Frame hash |
| ---: | ---: | ---: | ---: |
| 300 | 0.214 | 4680.4 | `ec0c6886` |
| 900 | 0.270 | 3703.1 | `ec0c6886` |
| 1800 | 0.262 | 3823.7 | `ec0c6886` |
| 3600 | 0.267 | 3751.1 | `ec0c6886` |

Full numbers and method in [benchmarks/snake/results.md](../../benchmarks/snake/results.md)
(reproduce with `python3 benchmarks/snake/bench.py`).

Screenshots: [gameplay](../../docs/screenshots/snake/gameplay.png), browser build [snake-wasm.png](snake-wasm.png).
