# sky-dash

2D side-scrolling endless rooftop runner in Modern C+: a faithful port of
[haseeb-heaven/awesome-goose](https://github.com/haseeb-heaven/awesome-goose)
`src/games2d/sky_dash/sky_dash.goose` (Goose, MIT).

The 960x540 world, the twilight sky bands, twinkling stars, segmented
synthwave sun, far/mid parallax skyline, the rooftop generator (520-wide
start roof, 82 px first gap, random 280-490 px roofs recycled off-screen),
variable jump + double jump, fast-fall slide, hovering drones, laser
barriers, coin arcs, cyan energy shield, the 340 -> 620 px/s speed ramp, the
`distance * 5 + coins * 25` score, the flowing scarf trail and the demo
autopilot are the original's, software-rendered into the same 960x540
framebuffer and playable in an SDL3 window.

▶ **[Play sky-dash in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=sky-dash)**

![sky-dash gameplay](../../docs/screenshots/sky-dash/gameplay.png)

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window + C+ software framebuffer) | `./build.sh` | `./bin/sky-dash` |
| WebAssembly | `../web/build-wasm.sh sky-dash` | `../web/index.html?app=sky-dash` |
| Windows | `./build.ps1` (`SDL3_DIR` required; not run on Windows here) | `bin\sky-dash.exe` |

## Controls

| Key | Action |
| --- | --- |
| Space / Up / W | jump (press again in the air for the double jump; 2 jumps per landing) |
| Down / S | slide on the ground (0.42 s, hitbox 46 -> 24 px) or fast-fall slam in the air (vy 520, 0.30 s) |
| P | pause / resume |
| R | restart the run (keeps the best score) |
| Space / R | run again after WIPEOUT |

## What was ported from awesome-goose

| Goose original (`sky_dash.goose`) | Here (`src/game.hp`) |
| --- | --- |
| `WORLD_W/H = 960/540`, `MAX_ROOFS 10`, `MAX_ENTS 40`, `MAX_PARTS 96`, `SCARF_LEN 6` | `SD_W/SD_H`, `SD_MAX_ROOFS/ENTS/PARTS`, `SD_SCARF_LEN` |
| `new_dash()`: roof widths `290 + rand*190`, heights `355 + rand*75`, gap `80 + rand*48`, accent hue `i % 3` | same `DashGame::reset()` |
| `populate_roof_entities()`: 3-coin arc (+26 px middle coin), laser `roll < 5` at `rx + rw*0.58` / drone at `rx + rw*0.60`, shield on `seg_idx % 4 == 2` | same `populate_roof_entities()` |
| `trigger_jump()` (-585 grounded / -540 air, 2 jumps), `trigger_slide()` (0.42 s / 520 slam 0.30 s), `player_height()` | same methods |
| `find_roof_under()` 12 px foot half-width; `step_dash()`: speed `min(340 + distance*0.025, 620)`, `distance += dx*0.08`, score `(int)distance*5 + coins*25`, gravity 1550, landing rule `prev_y <= roof_y+10`, roof recycle `< -60`, entity scroll/collision, shield absorb (`invuln_t = 1.0`), wipeout | same `DashGame::step()` one-to-one |
| `demo_autopilot()`: gap look-ahead (+48), laser (+125, jump when grounded or falling with jumps left), drone (+135, slide when grounded) | same `demo_autopilot()` |
| `render_dash()`: 6 sky bands, 28 stars with twinkle, 35-line striped sun, far skyline, mid towers with lit windows, roofs + neon trim + window band, coins/shields/lasers/drones, scarf, runner (legs/torso/head/visor or slide pose), particles | same 10 layers through `SdBatch::quad()` (alpha-blended) |
| `ui` HUD: `SCORE: n`, `COINS: n`, `SHIELD: ON` / `DIST: nm`, `BEST: n` + WIPEOUT / PAUSED prompts | `draw_hud()` with the same strings/colors (C+ 5x7 bitmap font) |
| CLI `--test`, `--demo`, `--frames N`, `--screenshot <path>` | `--selftest`/`--test`, `--demo`, `--frames N`, `--screenshot out.png` (+ `--shot out.ppm`, `--bench N`, `--held/--press/--seed`) |
| `gfx` batched dynamic 2D quad pipeline, procedural PCM audio | C+ software framebuffer on SDL3 (`games/common/fb.hp`, `stage.hp`, `png.hp`) - no GPU pipeline, no audio |

Not carried over: the sokol_gfx GPU vertex pipeline, the Roboto TTF HUD
(bitmap font instead) and the procedural PCM sound effects.

## Build

```sh
./build.sh       # macOS: brew install sdl3; Linux: apt-get install libsdl3-dev
./bin/sky-dash   # SDL3 window, 960x540
```

`build.sh` compiles `src/main.cp` (Modern C+, `--release --sanitize=none`)
against SDL3 and copies the binary to `dist/sky-dash-macos-arm64` on macOS
arm64. `build.ps1` documents the Windows build.

## Headless modes

```sh
./bin/sky-dash --selftest                     # 21 deterministic checks
./bin/sky-dash --test                         # Goose spelling, same checks
./bin/sky-dash --bench 900                    # JSON row: ms/frame, fps, hash, score, distance
./bin/sky-dash --shot out.ppm --demo --frames 150
./bin/sky-dash --screenshot out.png --demo --frames 150
./bin/sky-dash --shot out.ppm --frames 5 --press 256   # SPACE jump (bit 8)
./bin/sky-dash --shot out.ppm --frames 1 --held 64     # S slide (bit 6)
```

`--demo` is the original's demo autopilot with seed 909; without `--demo`
the run is manual (no input falls into the first gap, which is how the
WIPEOUT capture is made).

## Tests

```sh
python3 -m unittest tests/sky-dash/test_sky_dash.py -v
```

See [tests/sky-dash/README.md](../../tests/sky-dash/README.md).

## Benchmark

Apple Silicon MacBook Pro (arm64), release build, `python3 benchmarks/sky-dash/bench.py`:

| Frames | ms / frame | Frames per second | Frame hash | Score | Distance (m) | Coins |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 0.316 | 3164.3 | `c7b3db06` | 780 | 136.7 | 4 |
| 900 | 0.395 | 2530.1 | `c85cbcaa` | 2545 | 414.2 | 19 |
| 1800 | 0.316 | 3164.3 | `0fd1a497` | 5025 | 841.0 | 33 |
| 3600 | 0.416 | 2401.3 | `d07c46e7` | 10165 | 1733.9 | 60 |

Details in [benchmarks/sky-dash/results.md](../../benchmarks/sky-dash/results.md).
No external baseline is quoted: the Goose original is a windowed sokol_gfx
app without a headless benchmark mode, so these are the port's own measured
cost.

## Screenshots

| | |
| --- | --- |
| ![gameplay](../../docs/screenshots/sky-dash/gameplay.png) | ![rooftops](../../docs/screenshots/sky-dash/rooftops.png) |
| Gameplay at 2.5 s: double-jump arc over the rooftops (score 340) | Frame 60: liftoff over the first gap |
| ![wipeout](../../docs/screenshots/sky-dash/wipeout.png) | |
| WIPEOUT after missing the first rooftop gap with no input | |

The frames are captured headlessly with `--screenshot` (PNG, stored-deflate
blocks from `games/common/png.hp`, recompressed for the repo); the live
SDL3 window renders the same framebuffer.
