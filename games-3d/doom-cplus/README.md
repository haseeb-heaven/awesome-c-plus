# doom-cplus

A Doom-style software raycaster written in C+. One `game_step()` + `game_render()`
pair drives a native macOS window (AppKit shim in `src/mac_window.m`) and a
deterministic headless mode, so the same simulation is playable, testable and
benchmarkable.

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
- **Modes**: native window (`./bin/doom-cplus`), `--frames N` deterministic
  headless run with JSON summary, `--ppm file.ppm` frame dump,
  `--selftest` (5 assertions), `--bench N` (frames/sec).

## Why C+

The simulation uses static arrays and plain value structs — no heap churn per
frame — and the C+ compiler checks the indexing into the texture/entity tables
(`__cplus_bounds_check`) while keeping the C ABI for the AppKit shim. The
nullable-pointer annotations (`CPLUS_NULLABLE`) make the optional CLI outputs
explicit at the signature level.

## Build

```sh
./build.sh                 # macOS: clang shim + c+ build --release; Linux: headless binary
./build.ps1                # Windows: headless binary via c+ (window shim is macOS-only)
```

The C+ compiler is resolved from `$HOME/.capy/work/cplus-sdk/bin/c+`, then
`$CPLUS_BIN`, then `PATH`.

## Run

```sh
./bin/doom-cplus                    # native window (macOS)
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
