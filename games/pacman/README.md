# pacman

Namco's Pac-Man in Modern C+: a faithful port of
[floooh/pacman.c](https://github.com/floooh/pacman.c), Andre Weissflog's C
port of the 1980 arcade game (MIT). Not an "inspired by": the maze, the
pixel-per-tick movement, the ghost house, the four ghost AIs, the
scatter/chase timers, the frightened window, the fruit, the scores and the
attract screen are the original's, on the original's 224x288 logical
resolution drawn 3x with procedural arcade-style sprites.

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 window + C+ audio) | `./build.sh` | `./bin/pacman` |
| Browser (WebAssembly) | `web/build-wasm.sh pacman` | `web/index.html?app=pacman` |

![pacman gameplay](../../docs/screenshots/pacman/gameplay.png)

## Controls

| Key | Action |
| --- | --- |
| Arrows / WASD | move Pac-Man (he keeps moving in the last direction, turns are queued, corners are cut like the arcade) |
| any key | leave the attract screen / start the game |
| P | pause / resume |
| R | back to the attract screen (fresh game) |
| Esc | quit (native window) |

The attract screen is the original's: `1UP  HIGH SCORE  2UP`, the
`CHARACTER / NICKNAME` table (-SHADOW BLINKY, -SPEEDY PINKY, -BASHFUL INKY,
-POKEY CLYDE) with the four ghost sprites and their arcade colours, the
`10 PTS` / `50 PTS` pellet legend, blinking `PRESS ANY KEY TO START!` and
`CREDIT 0`.

## What was ported from pacman.c

| pacman.c | here (`src/game.hp`) |
| --- | --- |
| `game_init_playfield()` ASCII map -> tile RAM | `PAC_MAZE_MAP[31]` + `load_maze()`: 240 dots, 4 energizers, ghost-house door, tunnel row |
| 8x8 tiles, 16x16 sprites at 224x288 | logical 224x288, blitted 3x to 672x864 (`PAC_SCALE`) |
| `can_move()`, `move()` with `allow_cornering` | same functions, ported verbatim (Pac-Man corners, ghosts do not) |
| `dist_to_tile_mid()`, `is_tunnel()`, `is_redzone()` | same (`in_tunnel`, `in_redzone`) |
| `game_update_actors()` actor step | `update_actors()`: Pac-Man's 8-tick cadence (`tick % 8`), the 1-tick dot pause, 3-tick energizer pause, tile collision, score, fruit, ghost collision |
| `game_ghost_speed()` | `ghost_speed()`: house/leave half speed, frightened half speed, eyes 1.5x, tunnel (`(tick*2)%4`), corridor (`tick%7`) |
| `game_scatter_chase_phase()` | `scatter_chase_phase()`: 7s/20s/7s/20s/5s/20s/5s then chase forever |
| `game_update_ghost_state()` | `update_ghost_state()`: HOUSE -> LEAVE (dot counters 0/0/30/60, the 4s force timer, the 7/17/32 global counter after a lost life) -> SCATTER/CHASE/FRIGHTENED, EYES -> ENTERHOUSE -> LEAVEHOUSE |
| `game_update_ghost_target()` | `update_ghost_target()`: Blinky = Pac-Man, Pinky = 4 tiles ahead, Inky = doubled Pac-Man->Blinky vector, Clyde = Pac-Man if > 8 tiles else (0,34), scatter corners (25,0) (2,0) (27,34) (0,34), random target when frightened (`xorshift32`), (13,14) for eyes |
| `game_update_ghost_dir()` | `update_ghost_dir()`: one-tile look-ahead decision, order UP/LEFT/DOWN/RIGHT (ties go up), never reverse, no upwards turn in the red zones (x 11..16, y 14 / 26), house bob, leaving/entering paths |
| `game_pacman_should_move()`, `game_ghost_speed()` | same |
| `game_update_dots_eaten()` | `dots_eaten_update()`: 70th and 170th dot spawn the fruit for 10s, 244th wins the round, chomp sound per dot |
| `game_round_init()` | `game_round_init()`: 2 reserve lives, `lives--` per lost life (3 Pac-Men), global dot counter after a death, READY! 130 ticks, round clear -> round++ and a fresh 244-pellet maze |
| `game_tick()` freezes | `F_PRELUDE`, `F_READY`, `F_EAT_GHOST` (60 ticks), `F_DEAD` (60 + 150 ticks), `F_WON` (4s, maze flashes blue/white) |
| `game_update_tiles()` | HUD drawn every frame: `HIGH SCORE`, score, high score, reserve lives as Pac-Man icons, the last 7 rounds' fruits bottom-right, blinking energizers |
| `game_update_sprites()` | sprites: 4-frame Pac-Man mouth in 4 directions, 12-frame death, ghost eyes with pupils looking along `next_dir`, wavy skirt (2 frames), frightened blue/white ghost with zig-zag mouth, 200/400/800/1600 popups, 8 fruit sprites |
| `intro_tick()` | attract screen with the timed reveal of the character table, pellet legend and blinking prompt |
| `levelspec()` (fruit, bonus, fright ticks) | `PAC_FRUIT_ROUND`, `PAC_FRUIT_BONUS`, `PAC_FRIGHT_TICKS` (round 1 = 6s, round 2 = 5s, ... round 17+ = 1 tick) |
| `snd_func_*`, `snd_prelude` | sound ids queued by the core (`cp_sound()` / `take_sound()`): chomp (alternating pitch), energizer, ghost eaten, death, round clear, fruit, the classic start jingle, siren, frightened wobble. Native: square-wave voices via C+ `stdlib/audio.hp` (miniaudio). Browser: WebAudio in `web/game.js` (`PAC_TONES`). |
| ROM tile/sprite dumps | redrawn procedurally (`build_bg()` double-line blue walls with rounded convex corners, `pac_draw_pacman()`, `pac_draw_death()`, `pac_draw_ghost()`, `pac_draw_fruit()`) - no Namco ROM data is copied |

Not carried over: the original's debug markers (`DBG_MARKERS`) and its
register-dump wave data (the sound effects are synthesised). The original's
`FIXME`s (Pinky's "diagonal overflow", per-round ghost speeds) are also not
in the source, so they are not invented here.

## Build

```sh
./build.sh                 # macOS: brew install sdl3; Linux: apt-get install libsdl3-dev
./bin/pacman               # SDL3 window, 672x864, audio on
```

`build.sh` compiles `src/main.cp` (Modern C+, default safe mode) against
SDL3 and the C+ `stdlib/audio.hp`/miniaudio (if miniaudio is missing it builds
without sound and says so). Windows: use the same C+ toolchain (`c+ build
src\main.cp --release ...` with SDL3) - no PowerShell script is shipped; the
browser build below is the tested Windows path.

Browser build:

```sh
web/build-wasm.sh pacman    # rebuilds web/wasm/pacman.wasm and web/wasm/bundle.js
```

## Tests

```sh
python3 -m unittest tests/pacman/test_pacman.py -v     # headless, deterministic
./bin/pacman --selftest                                # the in-binary simulation
```

`--selftest` runs the deterministic simulation in the binary (35 checks: maze
and pellet count, wall collisions, cornering, pellet/energizer scoring, power
mode timing, the four ghost personalities, junction choices and red zones,
scatter/chase timers, speeds, the ghost house, frightened ghosts and eyes
returning home, death/lives/GAME OVER, level up, fruit, controls,
determinism). `tests/pacman/` also drives the real binary through the attract
screen, checks the WebAssembly module byte-for-byte against native for the
same input script, and plays the showcase page in headless Chrome.

Headless modes for scripts and screenshots:

```sh
./bin/pacman --bench 900
./bin/pacman --shot out.ppm --frames 420 --autostart --held 4
./bin/pacman --shot out.ppm --frames 470 --autostart --sched "0:4,350:1,381:4,428:2"
./bin/pacman --shot out.ppm --frames 3 --scenario eaten    # eaten | death | gameover | play
```

## Benchmark

Apple Silicon MacBook Pro (arm64), release build, `python3 benchmarks/pacman/bench.py`:

| Frames | ms / frame | Frames per second | Frame hash | Score |
| ---: | ---: | ---: | ---: | ---: |
| 300 | 0.366 | 2731.7 | `7a6210c0` | 10 |
| 900 | 0.177 | 5638.4 | `2498b154` | 230 |
| 1800 | 0.182 | 5502.9 | `719eb04e` | 300 |
| 3600 | 0.175 | 5710.4 | `30642ad3` | 70 |

Details in [benchmarks/pacman/results.md](../../benchmarks/pacman/results.md).

## Screenshots

| | |
| --- | --- |
| ![attract screen](../../docs/screenshots/pacman/attract.png) | ![READY](../../docs/screenshots/pacman/ready.png) |
| Attract screen: character table, pellet legend, `PRESS ANY KEY TO START!` | READY!: Blinky out, Pinky at the door, Inky and Clyde inside the house |
| ![gameplay](../../docs/screenshots/pacman/gameplay.png) | ![power mode](../../docs/screenshots/pacman/power-mode.png) |
| Gameplay: Pac-Man eating the row-26 corridor | Power mode: frightened blue ghosts after eating the energizer at (1,26) |
| ![ghost eaten](../../docs/screenshots/pacman/ghost-eaten.png) | ![death](../../docs/screenshots/pacman/death.png) |
| A frightened ghost eaten for 200 points | The death animation |
| ![game over](../../docs/screenshots/pacman/game-over.png) | ![browser wasm build](pacman-wasm.png) |
| GAME OVER after the third Pac-Man | The WebAssembly build renders the same frame (`pacman-wasm.png`, 386-frame hash `4d425edc`) |

The headless frames are captured with `--shot` (PPM, converted to PNG); the
browser card `pacman-wasm.png` is the frame the WebAssembly module renders for
the same input script as the native gameplay screenshot. The SDL3 window was
checked live on macOS (press Enter, hold left):

![native SDL3 window](../../docs/screenshots/pacman/native-window.png)
