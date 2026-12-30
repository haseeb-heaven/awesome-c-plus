# super-goose

Super Goose Bros: a 2D Mario-style side-scrolling platformer in Modern C+, a
faithful port of
[haseeb-heaven/awesome-goose](https://github.com/haseeb-heaven/awesome-goose)
`src/games2d/super_goose/super_goose.goose` (Goose, MIT).

**Four complete worlds** (`1-1 Sunny Meadow`, `1-2 Twilight Highlands`,
`1-3 Sunset Sky Bridges`, `1-4 Crimson Fortress` with animated lava moats
and the Victory Castle), mid-stage checkpoint flags, persistent JSON
save/resume, per-world retry, Mario-style inertia with coyote time and jump
buffer, `?`/`M` head-bonks, the Golden Feather power-up, cliff-aware
patrolling foes, stomp bounce, warp pipes, stage select (1-4) and the
180-second stage timer — the map data (112x15 tiles of 36 px), physics
constants and scoring are the original's, software-rendered into the same
960x540 framebuffer and playable in an SDL3 window.

▶ **[Play super-goose in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=super-goose)**

![super-goose gameplay](../../docs/screenshots/super-goose/gameplay.png)

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window + C+ software framebuffer) | `./build.sh` | `./bin/super-goose` |
| WebAssembly | `../web/build-wasm.sh super-goose` | `../web/index.html?app=super-goose` |
| Windows | `./build.ps1` (`SDL3_DIR` required; not run on Windows here) | `bin\super-goose.exe` |

## Controls

| Key | Action |
| --- | --- |
| Left / A, Right / D | move (acceleration 1450 grounded / 950 air, friction 1600 / 220, max 255 px/s) |
| Space / Up / W | jump (jump buffer 0.10 s, coyote time 0.10 s, hold to keep vy, apex 660² / 2·1380) |
| P | pause / resume |
| R | retry the current world (or its checkpoint); after VICTORY starts a new game |
| N | new game (world 1-1) |
| 1 / 2 / 3 / 4 | stage select: world 1-1 .. 1-4 |
| Space / R | continue after GAME OVER (retries the current world / checkpoint) |
| Esc | quit (native window) |

## What was ported from awesome-goose

| Goose original (`super_goose.goose`) | Here (`src/game.hp`) |
| --- | --- |
| `VIEW_W/H = 960/540`, `TILE = 36`, `MAP_W/H = 112/15`, `MAX_TILES 1680`, `MAX_ENEMIES 16`, `MAX_POPUPS 12`, `MAX_PARTS 64` | `SG_W/SG_H`, `SG_TILE`, `SG_MAP_W/H`, `SG_MAX_*` |
| `load_level_at()` worlds 1-3 layouts (ground runs, bricks, `?`/`M` blocks, pipes, coin arcs, sky bridges, staircases, flagpoles, checkpoints at 51/52/53/59) and world 1-4 (lava moats at x 54-55, stone bridges, fortress blocks, checkpoint 59) | same `load_level_at()` line for line |
| foe spawn lists and speeds (-72 / -86 / -92 / -98 px/s, 8/8/9/10 foes, 30x28) | same |
| `step_platform()`: friction/accel, 255 cap, coyote 0.10 s, jump buffer 0.10 s, jump -660 / cut -220, gravity 1380 / cap 680, tile X then Y resolution, head-bonk `bonk_block()`, coin/flagpole sweep, checkpoint activation (+300), feather physics (`vx 95`, `vy -140`, bounce), foe gravity 980, cliff reversal, stomp (`vy -380`, +200), big-form absorb (`invuln 1.4`), pit fall, camera follow | same `PlatformGame::step()` one-to-one |
| `load_level_at(..., at_checkpoint)` resets px/py/invuln/cam and clears foes behind the checkpoint | same |
| `retry_current_world()` keeps world + checkpoint, restores 3 lives, clears `big` | same |
| save JSON `{"version":1,"world_num":..,"unlocked_world":..,"checkpoint":..,"score":..,"coins":..,"big":..}` written atomically, corrupt JSON falls back to defaults | `encode_save_json()` / `decode_save_json()` / `save_progress_file()` (temp + rename) / `load_progress_file()`; default path `~/.cplus_super_goose_save.json` (the Goose original uses `~/.heaven_super_goose_save.json`; `--save <path>` overrides) |
| `make_save_data()` (won level saves the next world without checkpoint), `apply_save_data()` (banner kind 3) | same |
| `render_platform()`: per-world 3-band sky, 8 parallax clouds, 9 hills, animated lava, Victory Castle, the whole tile atlas (`G D B ? M U [ ] { } S C F K`) with bump offsets, feather, foes (cap/stalk/eyes or squashed), multi-quad Super Goose hero (feet, body, neck, scarf, wing, cap + crown, eye, beak), coin popups, particles | same layers through `sg_quad()` (alpha-blended) |
| `ui` HUD: `GOOSE n`, `COINS: n`, `WORLD 1-n [CP]`, `LIVES: n`, `TIME: n`, victory/clear/game-over/paused prompts, checkpoint/level/resume banners | `draw_hud()` with the same strings/colors (C+ 5x7 bitmap font) |
| CLI `--test`, `--demo`, `--frames N`, `--screenshot <path>`, `--save <path>` | `--selftest`/`--test`, `--demo`, `--frames N`, `--screenshot out.png`, `--save` (+ `--shot out.ppm`, `--bench N`, `--play N`, `--world 1-4`, `--seed`) |
| `gfx` batched dynamic 2D quad pipeline, procedural PCM audio | C+ software framebuffer on SDL3 (`games/common/fb.hp`, `stage.hp`, `png.hp`) - no GPU pipeline, no audio |

Not carried over: the sokol_gfx GPU vertex pipeline, the Roboto TTF HUD
(bitmap font instead) and the procedural PCM sound effects (`sfx_*` events
are still raised by the core for tests and future audio).

## Build

```sh
./build.sh         # macOS: brew install sdl3; Linux: apt-get install libsdl3-dev
./bin/super-goose  # SDL3 window, 960x540
```

`build.sh` compiles `src/main.cp` (Modern C+, `--release --sanitize=none`)
against SDL3 and copies the binary to `dist/super-goose-macos-arm64` on macOS
arm64. `build.ps1` documents the Windows build.

## Headless modes

```sh
./bin/super-goose --selftest                    # 73 deterministic checks
./bin/super-goose --test                        # Goose spelling, same checks
./bin/super-goose --bench 900                   # JSON row: ms/frame, fps, hash, score, world
./bin/super-goose --shot out.ppm --demo --frames 240
./bin/super-goose --screenshot out.png --demo --frames 30 --world 2
./bin/super-goose --play 1800 --demo --save /tmp/save.json   # headless demo run + save
./bin/super-goose --play 1 --demo --save /tmp/save.json      # resumes from the save
```

`--demo` is the original's demo controller with seed 2026 (powered-up hero,
score 1250, 7 coins). The headless `--play N --demo --save <path>` mode runs
the demo controller for N frames and persists the same JSON save the window
writes on checkpoint / level-clear / game-over events, then resumes from it
on the next run (`resumed: 1`).

## Tests

```sh
python3 -m unittest tests/super-goose/test_super_goose.py -v
```

See [tests/super-goose/README.md](../../tests/super-goose/README.md).

## Benchmark

Apple Silicon MacBook Pro (arm64), release build, `python3 benchmarks/super-goose/bench.py`:

| Frames | ms / frame | Frames per second | Frame hash | Score | Coins | World |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 0.085 | 11718.8 | `bf562369` | 1350 | 8 | 1 |
| 900 | 0.106 | 9390.5 | `883df279` | 4475 | 14 | 1 |
| 1800 | 0.121 | 8286.9 | `542ea785` | 5675 | 19 | 2 |
| 3600 | 0.175 | 5698.7 | `e72089e1` | 12320 | 31 | 4 |

Details in [benchmarks/super-goose/results.md](../../benchmarks/super-goose/results.md).
The demo controller clears world 1-1 at ~frame 1500 and reaches world 1-4
within 60 s of simulated play; no external baseline is quoted because the
Goose original is a windowed sokol_gfx app with no headless benchmark mode.

## Screenshots

| | |
| --- | --- |
| ![gameplay](../../docs/screenshots/super-goose/gameplay.png) | ![start](../../docs/screenshots/super-goose/start.png) |
| World 1-1 at 4 s of demo play: jumping a pipe, score 1350 | World 1-1 from the start tile |
| ![world 1-2](../../docs/screenshots/super-goose/world1-2.png) | ![world 1-3](../../docs/screenshots/super-goose/world1-3.png) |
| World 1-2 Twilight Highlands | World 1-3 Sunset Sky Bridges |
| ![world 1-4](../../docs/screenshots/super-goose/world1-4.png) | |
| World 1-4 Crimson Fortress: stone blocks, lava moat, `?` blocks | |

The frames are captured headlessly with `--screenshot` (PNG, stored-deflate
blocks from `games/common/png.hp`, recompressed for the repo); the live
SDL3 window renders the same framebuffer.
