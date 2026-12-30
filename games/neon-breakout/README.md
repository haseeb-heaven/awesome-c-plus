# neon-breakout

2D arcade breakout in Modern C+: a faithful port of
[haseeb-heaven/awesome-goose](https://github.com/haseeb-heaven/awesome-goose)
`src/games2d/neon_breakout/neon_breakout.goose` (Goose, MIT).

Not an "inspired by": the 800x600 world, the 6x10 neon brick grid (with two
armored 2-hit top rows), the ball radius/paddle size, the 330 + 35/level ball
speed, the angle-based paddle bounce (`rel * 1.05`), the 50-point combo chain,
the 10-frame ball trail, the gravity spark bursts, the 3 lives, the +500
level-clear bonus and the demo AI are the original's, software-rendered into
the same 800x600 framebuffer and playable in an SDL3 window.

▶ **[Play neon-breakout in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=neon-breakout)**

![neon-breakout gameplay](../../docs/screenshots/neon-breakout/gameplay.png)

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window + C+ software framebuffer) | `./build.sh` | `./bin/neon-breakout` |
| WebAssembly | `../web/build-wasm.sh neon-breakout` | `../web/index.html?app=neon-breakout` |
| Windows | `./build.ps1` (`SDL3_DIR` required; not run on Windows here) | `bin\neon-breakout.exe` |

## Controls

| Key | Action |
| --- | --- |
| Left / A, Right / D | move the paddle (560 px/s, clamped at the arena walls) |
| Space | launch the ball / pause / resume / restart after GAME OVER |
| R | new game |
| Esc | quit (native window) |

The HUD row shows `SCORE`, `COMBO` (the multiplier x1..xN), `LEVEL` and
`LIVES`; the same row is drawn from the game state headlessly.

## What was ported from awesome-goose

| Goose original (`neon_breakout.goose`) | Here (`src/game.hp`) |
| --- | --- |
| `WORLD_W/H = 800/600`, `COLS/ROWS = 10/6`, 60 bricks | `NB_W/NB_H`, `NB_COLS/NB_ROWS`, `NB_BRICKS` |
| `row_color()` palette (pink, orange, yellow, teal, blue, violet) and `reset_bricks()` margin 40, gap 8, 64.8x24 bricks at y 84, rows 0-1 hp 2 | same `BreakoutGame::row_color()` / `BreakoutGame::reset_bricks()` |
| `reset_ball()` speed `330 + (level-1)*35`, vx `*0.62`, vy `*-0.78`, trail refill | same `reset_ball()` |
| `emit_sparks()` 80-280 px/s random burst, 0.42 s life, 260 px/s² gravity | same `emit_sparks()` + `NbRng` |
| `step_game()`: demo AI paddle tracking (540 px/s), walls at 12/54, paddle at y 558 with `rel * 1.05` bounce, closest-point circle-vs-AABB bricks, `50 * combo` scoring, brick hp/remaining, level clear (+500), missed ball lives/GAME OVER | same `BreakoutGame::step()` one-to-one |
| `render_geometry()`: background grid, arena walls, brick bodies + rims + armored bar, sparks, 10-frame trail, ball glow + core, paddle glow/body/highlight (RGBA byte colors) | same quads through `NbBatch::quad()` (alpha-blended `fb_rect_alpha`) |
| `render_geometry()` vertex batch, `MAX_VERTS 8192` | `render()` returns the quad count (bounded by the same batch budget) |
| `ui` HUD: `SCORE: n`, `COMBO: xN`, `LEVEL: n`, `LIVES: n` + GAME OVER / PAUSED / launch prompt | `draw_hud()` with the same strings/colors (C+ 5x7 bitmap font) |
| CLI `--test`, `--demo`, `--frames N`, `--screenshot <path>` | `--selftest`/`--test`, `--demo`, `--frames N`, `--screenshot out.png` (+ `--shot out.ppm`, `--bench N`, `--held/--press/--seed`) |
| `gfx` batched dynamic 2D quad pipeline (custom GLSL→MSL/SPIR-V/HLSL), `ui` renderer, procedural PCM audio | C+ software framebuffer on SDL3 (`games/common/fb.hp`, `stage.hp`, `png.hp`) - no GPU pipeline, no audio |

Not carried over: the sokol_gfx GPU vertex pipeline (the port renders the
same quads on the CPU into an XRGB framebuffer and presents it with SDL3),
the Roboto TTF HUD (bitmap font instead), and the procedural PCM sound
effects (the native window is silent, like the repo's other SDL3 games).

## Build

```sh
./build.sh          # macOS: brew install sdl3; Linux: apt-get install libsdl3-dev
./bin/neon-breakout # SDL3 window, 800x600
```

`build.sh` compiles `src/main.cp` (Modern C+, `--release --sanitize=none`)
against SDL3 and copies the binary to `dist/neon-breakout-macos-arm64` on
macOS arm64. `build.ps1` documents the Windows build.

## Headless modes

```sh
./bin/neon-breakout --selftest                  # 17 deterministic checks
./bin/neon-breakout --test                      # Goose spelling, same checks
./bin/neon-breakout --bench 900                 # JSON row: ms/frame, fps, hash, score
./bin/neon-breakout --shot out.ppm --demo --frames 60
./bin/neon-breakout --screenshot out.png --demo --frames 60
./bin/neon-breakout --shot out.ppm --frames 1 --press 256   # SPACE launches (bit 8)
./bin/neon-breakout --shot out.ppm --frames 30 --held 8     # hold Right (bit 3)
```

`--demo` reproduces the original's demo setup: seed 777, the pre-cleared
pocket (rows 4-5, columns 3-6 -> 52 bricks), score 650, combo 3 and the aimed
ball at (395, 265) with velocity (185, -295), driven by the tracking AI.

## Tests

```sh
python3 -m unittest tests/neon-breakout/test_neon_breakout.py -v
```

See [tests/neon-breakout/README.md](../../tests/neon-breakout/README.md).

## Benchmark

Apple Silicon MacBook Pro (arm64), release build, `python3 benchmarks/neon-breakout/bench.py`:

| Frames | ms / frame | Frames per second | Frame hash | Score | Level | Bricks left |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 0.832 | 1202.3 | `58794a57` | 950 | 1 | 49 |
| 900 | 0.631 | 1585.2 | `1e4c5ae6` | 1200 | 1 | 46 |
| 1800 | 0.597 | 1673.9 | `52fb3b6f` | 1250 | 1 | 45 |
| 3600 | 0.201 | 4981.9 | `74cffd0c` | 1250 | 1 | 45 |

Details in [benchmarks/neon-breakout/results.md](../../benchmarks/neon-breakout/results.md).
No external baseline is quoted: the Goose original is a windowed sokol_gfx
app without a headless benchmark mode, so these are the port's own measured
cost.

## Screenshots

| | |
| --- | --- |
| ![gameplay](../../docs/screenshots/neon-breakout/gameplay.png) | ![launch](../../docs/screenshots/neon-breakout/launch.png) |
| Demo gameplay: the ball breaking through the pre-cleared pocket (frame 60) | Launch screen: ball on the paddle, SPACE prompt |
| ![paused](../../docs/screenshots/neon-breakout/paused.png) | ![bricks-broken](../../docs/screenshots/neon-breakout/bricks-broken.png) |
| PAUSED overlay | 4.3 s of demo play: score 950, 49 bricks left |

The frames are captured headlessly with `--screenshot` (PNG, stored-deflate
blocks from `games/common/png.hp`, recompressed for the repo); the live
SDL3 window renders the same framebuffer.
