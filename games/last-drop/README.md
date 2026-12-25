# last-drop

A small 3D arena game written in C+: a pseudo-3D raycaster arena with three
bosses fought in sequence, seeded procedural arena geometry, particle bursts,
and a procedural audio track synthesized from recorded gameplay events. The
window and input come from SDL3 through the Modern C+ `Stage` class; sound
effects play through the C+ `stdlib/audio.hp` engine (miniaudio).

![last-drop WARDEN fight](../../docs/screenshots/last-drop/last-drop-warden.png)
![last-drop LANCER fight](../../docs/screenshots/last-drop/last-drop-boss2.png)

## What it does

- **Arena**: 32x32 grid generated from a seed — outer wall, a ring of eight
  2x2 pillars, four seeded 2x2 blocks kept out of the spawn zone. Wall tiles
  are procedurally textured (violet tech / blue slate / teal crystal) with
  distance fog and a perspective floor grid.
- **Three bosses**, each with its own silhouette, colour and attack pattern:

  | # | Boss | HP | Movement | Attack |
  | --- | --- | ---: | --- | --- |
  | 0 | WARDEN | 220 | approaches to mid range and sidesteps | 10-way rotating radial ring every 1.7 s |
  | 1 | LANCER | 280 | orbits, then charges straight at the player | 3-shot spread every 1.15 s |
  | 2 | OVERLORD | 340 | strafes at range | 14-way burst + 2 homing orbs every 2.0 s |

- **Combat**: player bolts (fire on `Space`, 10-frame cooldown, 34 dmg) vs.
  boss bullets; projectiles die on walls, spawn particles; a boss dies with a
  48-particle burst and the next one spawns after 1.6 s.
- **HUD**: boss name + health bar, bosses-defeated counter, player HP, timer,
  weapon cooldown, minimap with walls, boss, bullets and player, hurt flash,
  `ARENA CLEARED` / death overlays.
- **Procedural audio**: gameplay events (shot, hit, boss fire, boss death,
  player hurt) are timestamped and synthesized into a 10 s 22.05 kHz 16-bit
  mono WAV with square/saw/sine/noise voices (`--audio out.wav`). In the
  window each event also plays its synthesized one-shot through the C+
  `stdlib/audio.hp` engine (miniaudio backend).
- **Fixed timestep** 1/60 s; deterministic seeded RNG.

## Modes

| Command | What it does |
| --- | --- |
| `./bin/last-drop` | SDL3 window (Modern C+ `Stage`), manual controls, live audio |
| `./bin/last-drop --auto default` | SDL3 window, built-in bot plays |
| `./bin/last-drop --frames N [--ppm f.ppm] [--audio f.wav]` | deterministic bot run, JSON summary |
| `./bin/last-drop --selftest` | 7 assertions (arena, bosses, combat, bot clear, audio, render) |
| `./bin/last-drop --bench N` | ms/frame and frames/sec |

## Why C+

The whole game state is one Modern C+ class (`Game`) with methods for
init/step/render and a `std::vector<SoundEvent, arena>` event log drained by
the audio renderer and the window; bullets and particles stay in fixed value
arrays so there is no per-frame heap allocation. `Stage` (`src/stage.hp`) owns
the SDL3 window, renderer, streaming texture and keyboard state, `Framebuffer`
owns its pixels, and `audio_engine` / `audio_context` from the C+ standard
library play the sound effects — all released deterministically in `drop()`.
No hand-written platform shim remains.

## Build / run

```sh
./build.sh                                  # c+ build --release + miniaudio object, linked with SDL3
./build.ps1                                 # Windows build (set SDL3_DIR and MINIAUDIO_DIR)
./bin/last-drop --auto default              # play
```

The C+ compiler is resolved from `$HOME/.capy/work/cplus-sdk/bin/c+`, then
`$CPLUS_BIN`, then `PATH`. Window/input library: **SDL3** (`sdl3` /
`brew install sdl3` / `libsdl3-dev`). Audio: C+ `stdlib/audio.hp` over
**miniaudio** (`miniaudio_impl.c` compiled once with clang; set `MINIAUDIO_DIR`
if the SDK copy is elsewhere). Headless modes need no display or audio device.

## Controls

| Key | Action |
| --- | --- |
| `W` `A` `S` `D` | move / strafe |
| `←` `→` | turn |
| `Shift` | run |
| `Space` / `F` | fire |
| `R` | restart |
| `Esc` | quit |

## Run in the browser (WebAssembly)

The same Modern C+ source builds to WebAssembly: `web/build-wasm.sh` lowers
`src/main.cp` with `c+ --emit-c` and compiles it with
`clang --target=wasm32 -nostdlib` against the freestanding mini-libc in
`web/wasm_shim/` (no emscripten, no wasi-sdk). `wasm/lastdrop_wasm.cp` is the thin
entry wrapper linked with that lowered source.

Exports: `cp_init()` → pixel count, `cp_reset()`, `cp_frame(dt, held, pressed)`
(advances one tick and renders), `cp_fb()` → RGBA8888 bytes, `cp_w()`,
`cp_h()`, `cp_hash()`. The key bitmask matches `web/wasm_shim/game_keys.h`.

Open `web/index.html` (or run `web/build-wasm.sh` then serve `web/`) to play
it: W/S move · A/D strafe · ←/→ turn · Space shoot · Shift run · R restart.

## Tests

```sh
python3 -m unittest discover -s tests/last-drop -v
```

## Benchmark

| Frames | ms / frame | Frames per second |
| ---: | ---: | ---: |
| 300 | 5.16 | 194 |
| 600 | 6.35 | 158 |
| 1200 | 7.05 | 142 |

Full output and methodology: [benchmarks/last-drop/results.md](../../benchmarks/last-drop/results.md).
