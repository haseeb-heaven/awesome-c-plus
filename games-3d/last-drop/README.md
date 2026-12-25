# last-drop

A small 3D arena game written in C+: a pseudo-3D raycaster arena with three
bosses fought in sequence, seeded procedural arena geometry, particle bursts,
and a procedural audio track synthesized from recorded gameplay events.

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
  mono WAV with square/saw/sine/noise voices (`--audio out.wav`).
- **Fixed timestep** 1/60 s; deterministic seeded RNG.

## Modes

| Command | What it does |
| --- | --- |
| `./bin/last-drop` | native window (macOS AppKit shim), manual controls |
| `./bin/last-drop --auto default` | native window, built-in bot plays |
| `./bin/last-drop --frames N [--ppm f.ppm] [--audio f.wav]` | deterministic bot run, JSON summary |
| `./bin/last-drop --selftest` | 7 assertions (arena, bosses, combat, bot clear, audio, render) |
| `./bin/last-drop --bench N` | ms/frame and frames/sec |

## Why C+

The whole game state is one value struct (`Game`) with fixed-size arrays for
bullets, particles and events — no per-frame heap allocation — and the C+
compiler inserts checked indexing for the arena and entity tables. The window
is a tiny Objective-C AppKit shim (`src/mac_window.m`) that presents the
framebuffer; everything else is C+.

## Build / run

```sh
./build.sh                                  # macOS (clang shim + c+ build --release);
                                            # Linux builds the headless binary
./build.ps1                                 # Windows headless build (documented)
./bin/last-drop --auto default              # play
```

The C+ compiler is resolved from `$HOME/.capy/work/cplus-sdk/bin/c+`, then
`$CPLUS_BIN`, then `PATH`.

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
