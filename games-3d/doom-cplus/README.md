# doom-cplus

A Doom-style raycaster written in C+. One `Game` class (Modern C+ methods
`init()`, `step()`, `render()`) drives an SDL3 window — presented through the
Modern C+ `Stage` class in `src/stage.hp` — and a deterministic headless mode,
so the same simulation is playable, testable and benchmarkable on macOS, Linux
and Windows.

![doom-cplus gameplay](../../docs/screenshots/doom-cplus/doom-gameplay.png)

## What it does

- **Fixed timestep** (1/60 s accumulator, clamped) independent of render rate.
- **DDA raycasting** against a 24x24 arena with four procedural wall textures
  (stone, red brick, tech panel, acid), side shading, distance fog and
  gradient ceiling/floor.
- **Billboard enemies** (12, three kinds with distinct silhouettes, speed and
  HP) with depth-buffered sprite columns, line-of-sight chasing, melee attacks,
  hit flashes, and a 1.05 s attack cooldown.
- **Hitscan shooting**: cone + line-of-sight test, 30-44 damage, recoil,
  muzzle flash, spread that tightens with distance.
- **HUD**: health and ammo bars, kill counter, score, tick, minimap with living
  enemies, crosshair, damage flash, `YOU DIED` / `ARENA CLEARED` screens.
- **Modes**: SDL3 window (`./bin/doom-cplus`), `--frames N` deterministic
  headless run with JSON summary, `--ppm file.ppm` frame dump,
  `--selftest` (5 assertions), `--bench N` (frames/sec).

## Why C+

The whole arena is one Modern C+ value: `class Game` owns the player, enemy
table and the 24x24 tile map stored in a `std::vector<int, arena>`, with
methods for init/step/render and a `drop()`; `class Framebuffer` owns its pixel
buffer and releases it in `drop()`; `class Stage` (`src/stage.hp`) owns the
SDL3 window, renderer, streaming texture and keyboard state with RAII cleanup.
There is no hand-written platform code — window, input and timing are SDL3
(the C+ stdlib's window/input backend), matching `examples/apps/games` and the
C+ SDK's own SDL3 hosts. The nullable-pointer annotations (`CPLUS_NULLABLE`)
make the optional CLI outputs explicit at the signature level.

## Build

```sh
./build.sh                 # c+ build --release linked with SDL3 (macOS and Linux)
./build.ps1                # Windows build via c+ (set SDL3_DIR to an SDL3 devel tree)
```

The C+ compiler is resolved from `$HOME/.capy/work/cplus-sdk/bin/c+`, then
`$CPLUS_BIN`, then `PATH`. Window/input library: **SDL3** (package `sdl3`;
`brew install sdl3` on macOS, `apt-get install libsdl3-dev` on Linux).
Headless modes need no display.

## Run

```sh
./bin/doom-cplus                    # SDL3 window
./bin/doom-cplus --auto default     # window with built-in bot driving input
./bin/doom-cplus --frames 600 --ppm frame.ppm   # headless, JSON summary + frame dump
./bin/doom-cplus --selftest         # deterministic assertions
./bin/doom-cplus --bench 600        # frames/sec measurement
```

## Controls

| Key | Action |
| --- | --- |
| `W` `A` `S` `D` | move / strafe |
| `←` `→` (or arrows up/down to walk) | turn |
| `Shift` | run |
| `Space` / `F` | fire |
| `R` | restart |
| `Esc` | quit |

## Run in the browser (WebAssembly)

The same Modern C+ source builds to WebAssembly: `web/build-wasm.sh` lowers
`src/main.cp` with `c+ --emit-c` and compiles it with
`clang --target=wasm32 -nostdlib` against the freestanding mini-libc in
`web/wasm_shim/` (no emscripten, no wasi-sdk). `wasm/doom_wasm.cp` is the thin
entry wrapper linked with that lowered source.

Exports: `cp_init()` → pixel count, `cp_reset()`, `cp_frame(dt, held, pressed)`
(advances one tick and renders), `cp_fb()` → RGBA8888 bytes, `cp_w()`,
`cp_h()`, `cp_hash()`. The key bitmask matches `web/wasm_shim/game_keys.h`.

Open `web/index.html` (or run `web/build-wasm.sh` then serve `web/`) to play
it: W/S move · A/D strafe · ←/→ turn · Space shoot · Shift run · R restart.

## Tests

```sh
python3 -m unittest discover -s tests/doom-cplus -v
```

## Benchmark

Headless simulation + full 960x600 render per frame, Apple Silicon MacBook Pro,
release build (`--bench N`):

| Frames | ms / frame | Frames per second |
| ---: | ---: | ---: |
| 300 | 5.57 | 180 |
| 600 | 5.57 | 180 |
| 1200 | 5.42 | 185 |

Full output and methodology: [benchmarks/doom-cplus/results.md](../../benchmarks/doom-cplus/results.md).
