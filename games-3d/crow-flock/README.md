# crow-flock

Boids flock simulation in C+ with an arena-carved spatial hash grid, a real
SDL3 window driven by the Modern C+ `Stage` class, an O(N²) reference path, and
an optional WebAssembly build of the same simulation core.

![crow-flock](../../docs/screenshots/crow-flock/crow-flock.png)

## What it does

- **Flock** of 2,048 boids (up to 8,192, `--boids N`) in a 1280x800 toroidal
  world. Classic Reynolds steering: separation (radius 12), alignment and
  cohesion (perception 28), each rule steering toward max speed, acceleration
  clamped, speed clamped to 38..88 units/s.
- **Spatial hash grid in a reusable frame arena**: every frame the bump arena
  is reset and four arrays are carved from it — cell counts (1000), prefix-sum
  bucket starts (1001), write cursors (1000) and the boid index list (N) —
  then boids are counting-sorted into 32x32 cells and each boid inspects only
  its 3x3 cell neighbourhood. For 1000 boids the arena footprint is a constant
  16,008 bytes per frame (4 bumps); nothing is allocated per frame.
- **`--naive`** runs the O(N²) reference loop for comparison (same forces,
  same integration) — 63x more distance checks at 300 steps.
- **Rendering** (960x600): dark gradient, optional grid overlay (`G`), boid
  triangles coloured by heading, speed-scaled, HUD with boids, avg speed, avg
  neighbours, pair checks/frame, tick and FPS. The frame is presented by an
  SDL3 streaming texture through the `Stage` class (window, renderer, input
  queue, held-key state) — no platform-specific window code.
- **Modern C+ layers**: `Stage` (`src/stage.hp`, window + input over SDL3, RAII
  `drop()`), `Framebuffer` (`src/fb.hp`, owns its pixel buffer, `drop()`),
  `FlockBuf` (owns the simulation state, `drop()`), and the distinct-colour
  selftest sample stored in a `std::vector<uint32_t, arena>`.
- **WebAssembly**: `src/flock_core.h` (no libc allocation, no libm needed) is
  compiled freestanding with `clang --target=wasm32 -nostdlib` into a 3.7 KB
  module exporting `flock_init/flock_step/flock_hash/...`. After 120 steps of
  1000 boids the WASM state hash equals the native binary's (`d68f9d2e`).

## Why C+

The whole simulation core is a header of static inline functions over SoA
float arrays and a caller-provided arena, shared verbatim by the native C+
build and the freestanding WASM build. Local pointer views (`float *px =
f->px`) keep the inner neighbour loop at plain C cost while the rest of the
program keeps C+'s checked array indexing; the arena guarantees deterministic
memory use per frame. The host program itself is Modern C+: owning classes
with `drop()`, a `std::vector<T, arena>` container, and SDL3 (the C+ stdlib's
window/input backend) instead of any hand-written platform shim.

## Build / run

```sh
./build.sh        # c+ build --release linked with SDL3 + optional wasm32 module
./build.ps1       # Windows build (set SDL3_DIR to an SDL3 devel tree)
./bin/crow-flock                                  # SDL3 window, 2048 boids
./bin/crow-flock --auto default --seconds 3       # window with grid visible, auto-exit
./bin/crow-flock --frames 300 --boids 1000 --ppm f.ppm
./bin/crow-flock --selftest
./bin/crow-flock --bench 300 --boids 2048          # spatial hash
./bin/crow-flock --bench 6 --boids 2048 --naive    # O(N^2) reference
```

Window/input library: **SDL3** (`src/stage.hp` wraps SDL3's window, renderer,
streaming texture and keyboard events; package `sdl3`, `brew install sdl3` on
macOS, `libsdl3-dev` on Linux). Headless modes (`--frames`, `--selftest`,
`--bench`) never open a window and need no display.

## Controls (window)

| Key | Action |
| --- | --- |
| `G` | toggle grid overlay |
| `Space` | pause / resume |
| `R` | reset flock |
| `+` / `-` | add / remove 256 boids |
| `Esc` | quit |

## Run in the browser (WebAssembly)

The same Modern C+ source builds to WebAssembly: `web/build-wasm.sh` lowers
`src/main.cp` with `c+ --emit-c` and compiles it with
`clang --target=wasm32 -nostdlib` against the freestanding mini-libc in
`web/wasm_shim/` (no emscripten, no wasi-sdk). `wasm/crow_wasm.cp` is the thin
entry wrapper linked with that lowered source.

Exports: `cp_init()` → pixel count, `cp_reset()`, `cp_frame(dt, held, pressed)`
(advances one tick and renders), `cp_fb()` → RGBA8888 bytes, `cp_w()`,
`cp_h()`, `cp_hash()`. The key bitmask matches `web/wasm_shim/game_keys.h`.

Open `web/index.html` (or run `web/build-wasm.sh` then serve `web/`) to play
it: G grid · Space pause · R reseed · +/- add or remove 256 boids.

## Tests

```sh
python3 -m unittest discover -s tests/crow-flock -v
```

`--selftest` asserts: grid placement, grid neighbour counts == brute force for
every boid, grid step == naive step exactly, arena reuse (constant bytes and
bumps across 30 frames), speed/bounds invariants, determinism, seed
independence, and a non-trivial render. The test suite also instantiates
`bin/flock.wasm` in Node and compares its state hash to the native binary,
checks that the window layer is the SDL3 `Stage` (no AppKit shim), and drives
the windowed mode headlessly with `SDL_VIDEODRIVER=dummy`.

## Benchmark (2048 boids, 300 steps)

| Implementation | Steps / second | ms per frame | Relative |
| --- | ---: | ---: | ---: |
| C+ native, spatial hash grid (release) | 465.5 | 2.15 | 1.00x |
| C+ native, naive O(N^2) | 112.3 | 8.91 | 0.24x |
| Node.js 26 baseline (same grid) | 553.2 | 1.81 | 1.19x |
| WebAssembly in Node 26 | 246.0 | 4.07 | 0.53x |
| Pure Python 3.15 baseline | 18.7 | 53.5 | 0.04x |

Full output, methodology and notes: [benchmarks/crow-flock/results.md](../../benchmarks/crow-flock/results.md).
