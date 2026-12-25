# formula-cplus

A procedural racing game in C+: five circuits generated from track-segment
lists, twenty cars simulated with flat SoA arrays, a top-down renderer with
kerbs, centreline dashes, minimap and leaderboard, an SDL3 window driven by the
Modern C+ `Stage` class, and a deterministic headless race report.

![formula-cplus race](../../docs/screenshots/formula-cplus/formula-race.png)

## What it does

- **Five procedural circuits**, each defined by 10 segments of
  `(length, curvature, width)`. The builder integrates the centreline at 1-unit
  spacing, rescales the total heading change to exactly 2π and distributes the
  closure error linearly so the loop closes (gap < 1.5 units):

  | # | Circuit | Length (units) | Character |
  | --- | --- | ---: | --- |
  | 0 | APEX RING | 1180 | long straights, one kink, three sweepers |
  | 1 | VELVET BAY | 1030 | flowing esses |
  | 2 | IRON LOOP | 1140 | squared-off corners, fast back straight |
  | 3 | CINDER PARK | 1000 | slow technical infield |
  | 4 | GRAND SPIRAL | 1040 | fast outer sweep into a tight chicane |

- **20 cars, flat SoA arrays** (`x, y, ang, speed, lat, prog, lap, lap_t, best,
  total, place, skill, pref_lat, color`): each car has a skill factor
  (0.86-1.0) and preferred racing line; corner speed comes from the curvature
  ahead (`v = sqrt(LAT_ACC * skill / |k|)`), followed by throttle/brake
  approach, slipstream when close behind, and a lateral overtaking move when a
  slower car is in the same lane.
- **Race logic**: staggered 20-car grid, lap/lap-time/best-lap tracking,
  finish order, live position sorting, 2 laps by default.
- **Rendering** (960x600): grass gradient, camera rotated behind car 0, ~490
  road quads, red/white kerbs, dashed centreline, 20 car sprites (body,
  shadow, windscreen), HUD (position, lap, km/h, circuit name), live top-6
  leaderboard, minimap of the whole circuit, race-over overlay.
- **Modes**: SDL3 window, `--auto race` deterministic race report (JSON),
  `--frames N` deterministic snapshot, `--selftest`, `--bench N`, `--ppm`.

## Why C+

The race is a Modern C+ class (`Race`) with methods for init/step/positions
over SoA float arrays — one cache-friendly sweep per timestep; each circuit is
a `Track` class whose segment list is a `std::vector<Seg, arena>`. `Stage`
(`src/stage.hp`) owns the SDL3 window, renderer, streaming texture and keyboard
state, and `Framebuffer` owns its pixels — both release in `drop()`. No
hand-written platform shim remains; window and input are SDL3, the backend used
by the C+ standard library.

## Build / run

```sh
./build.sh          # c+ build --release linked with SDL3 (macOS and Linux)
./build.ps1         # Windows build via c+ (set SDL3_DIR to an SDL3 devel tree)
./bin/formula-cplus --circuit 0 --laps 3                 # SDL3 window, auto-pilot for car 0
./bin/formula-cplus --auto race --circuit 2 --laps 2     # JSON race report
./bin/formula-cplus --frames 300 --circuit 1 --ppm f.ppm # deterministic snapshot
./bin/formula-cplus --selftest
./bin/formula-cplus --bench 600
```

Window/input library: **SDL3** (`sdl3`; `brew install sdl3` on macOS,
`apt-get install libsdl3-dev` on Linux). Headless modes need no display.

## Controls (window)

| Key | Action |
| --- | --- |
| `W` / `S` | throttle / brake (manual mode) |
| `A` / `D` | steer left / right |
| `Space` | toggle auto-pilot |
| `R` | restart race |
| `Esc` | quit |

## Run in the browser (WebAssembly)

The same Modern C+ source builds to WebAssembly: `web/build-wasm.sh` lowers
`src/main.cp` with `c+ --emit-c` and compiles it with
`clang --target=wasm32 -nostdlib` against the freestanding mini-libc in
`web/wasm_shim/` (no emscripten, no wasi-sdk). `wasm/formula_wasm.cp` is the thin
entry wrapper linked with that lowered source.

Exports: `cp_init()` → pixel count, `cp_reset()`, `cp_frame(dt, held, pressed)`
(advances one tick and renders), `cp_fb()` → RGBA8888 bytes, `cp_w()`,
`cp_h()`, `cp_hash()`. The key bitmask matches `web/wasm_shim/game_keys.h`.

Open `web/index.html` (or run `web/build-wasm.sh` then serve `web/`) to play
it: Space autopilot on/off · W/S throttle/brake · A/D steer · R restart.

## Tests

```sh
python3 -m unittest discover -s tests/formula-cplus -v
```

## Benchmark

| Frames | ms / frame | Frames per second | Car-steps / second |
| ---: | ---: | ---: | ---: |
| 300 | 3.89 | 257 | 5.14M |
| 600 | 3.47 | 289 | 5.77M |
| 1200 | 3.33 | 300 | 6.00M |

Full output and methodology: [benchmarks/formula-cplus/results.md](../../benchmarks/formula-cplus/results.md).
