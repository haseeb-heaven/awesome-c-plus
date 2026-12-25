# formula-cplus

**Formula Blood, ported to Modern C+.** A 3D grand-prix game drawn entirely by
code: five circuits whose outlines spell **B L O O D**, twenty cars from ten
teams, per-tyre physics, rival drivers, pit stops, slipstream, DRS, energy
boost, tyre wear and damage, a chase camera, a software 3D renderer, a
synthesised engine, and single races, a five-round championship and time
trials.

A faithful port of [robzilla1738/Formula-Blood](https://github.com/robzilla1738/Formula-Blood)
(Blood language, MIT, ~13,700 lines) to Modern C+ (~4,900 lines in
`src/`). Playable at [formula-blood.vercel.app](https://formula-blood.vercel.app)
in the original.

![Bastion, harbour town](../../docs/screenshots/formula-cplus/formula-bastion.png)

| Bastion — harbour town | Lionheart — autumn parkland |
| --- | --- |
| ![Bastion](../../docs/screenshots/formula-cplus/formula-bastion.png) | ![Lionheart](../../docs/screenshots/formula-cplus/formula-lionheart.png) |
| **Obsidian Bay — wet city, midnight, neon** | **Oldwood — mountain forest in the rain** |
| ![Obsidian Bay](../../docs/screenshots/formula-cplus/formula-obsidian-bay.png) | ![Oldwood](../../docs/screenshots/formula-cplus/formula-oldwood.png) |
| **Dominion — red desert at dusk** | **Garage — session, circuit, team, rivals, assists** |
| ![Dominion](../../docs/screenshots/formula-cplus/formula-dominion.png) | ![Garage](../../docs/screenshots/formula-cplus/formula-garage.png) |

## The five circuits

Each circuit is traced from corner-point lists and then rounded, smoothed and
rescaled into a closed loop (2.5 m samples, exact closure). The racing line,
corner speed limits, kerbs, run-off, walls, grandstands and DRS zones are
derived from the geometry, exactly as in the original's `circuit.blood`:

| Letter | Circuit | Length | Apexes | Setting |
| --- | --- | ---: | ---: | --- |
| **B** | Bastion | 3650 m | 22 | Harbour town, round the houses |
| **L** | Lionheart | 5800 m | 28 | Autumn parkland under a castle |
| **O** | Obsidian Bay | 4950 m | 22 | Wet city, midnight, neon |
| **O** | Oldwood | 6900 m | 24 | Mountain forest in the rain |
| **D** | Dominion | 5600 m | 26 | Red desert at dusk |

## What is in the game

- **Twenty cars, ten teams** (`BLOOD`, `ANOMALY`, `OPENCODE`, `KESTREL`, …)
  with the original drivers, car numbers, skills and colours, a qualifying
  grid, and a rival driver per car: skill, lane choice, overtaking, pit calls.
- **Per-tyre physics** (`Machine`): four contact patches each with load,
  grip, slip angle and wear; downforce and drag that change with speed;
  soft/medium/hard/inter/wet compounds; rubbered-in track; wet grip; engine
  torque, gear ratios, brakes and ERS boost (`Shift`).
- **Race rules**: lights out, lap counting, sector and lap times, live
  positions, fastest lap, points (25-18-15-12-10-8-6-4-2-1), a five-round
  championship, and time trial.
- **Pit stops**: call the pit (`P`), the AI takes the pit lane, the pit limiter,
  your box, the stop time, new tyres, a clean car.
- **Weather and time**: dry, dusk, night, heavy rain; wet circuits change grip,
  spray, sky, light and visibility (Oldwood's rain overlay, Obsidian Bay's neon).
- **The world from code**: road, kerbs, run-off, walls, terrain, gantries, pit
  buildings, grandstands, mountains, and scenery per venue — harbour houses,
  autumn trees and a castle, neon towers, pines, cacti, rocks and hangars. No
  models, no textures, no images: every triangle is generated.
- **The car from code**: a procedural F1 car per team — livery, nose, wings,
  halo, engine cover, tyres with compound stripes, DRS flap, rain light, ERS
  glow.
- **Renderer**: a software 3D rasteriser in `src/render.hp` — camera
  projection, near-plane clipping, z-buffer, flat shading, distance fog, sky
  gradient with sun and stars, and a 768x432 3D view upscaled to 960x540 with
  the HUD drawn at full resolution.
- **HUD and menus**: position, lap, timer, speed and gear, ERS, tyres, damage,
  boost, live top-8 leaderboard with gaps, minimap, title screen, garage
  (session / circuit / team / rival level / assists, circuit card with the
  letter outline), results, championship table and pause.
- **Audio**: synthesised engine (sawtooth revs by gear and speed), wind and
  boost whine, through an SDL3 audio stream (`class Audio`, silence with
  `--mute`).

## What maps to what

The port keeps the original's structure, so the two can be read side by side:

| Original (`src/*.blood`) | This port (`src/*.hp`) | Contents |
| --- | --- | --- |
| `circuit.blood` | `track.hp` | venue data, five corner lists, rounding, racing line, corner speed solver, kerbs / run-off / walls, DRS zones, pit lane |
| `drive.blood` | `physics.hp` | `Machine` per-tyre physics, pedals, grip, rubber, bite, barrier contact, pit lane |
| `race.blood` | `race.hp` | `Driver` / `Race`, the 20-car grid, rival thinking and lane choice, pit path and box, slipstream and DRS, lap counting, points |
| `game.blood` | `game.hp` | `Game`: title / garage / grid / race / done, grand prix, season and time trial, grid line-up, assists, cameras |
| `hud.blood` | `ui.hp` | HUD, title, garage, result and championship tables, pause, minimap |
| `world.blood`, `town.blood`, `props.blood`, `places.blood` | `world.hp` | per-venue themes, terrain and heights, road / kerbs / walls mesh, gantries, pits, grandstands, mountains, venue scenery, the car model |
| `render.blood`, `gfx.blood`, `mesh.blood`, `sky.blood` | `render.hp` | `TriMesh`, projection, clipping, z-buffer, shading, fog, sky, sun, stars, rain, spray and smoke puffs |
| `font.blood`, `type.blood` | `font.hp` | the 5x7 bitmap typeface |
| `formula.blood` | `mathx.hp` | scale constants: tyre grip, downforce, drag, power, colours, RNG |
| `audio.blood`, `score.blood` | `audio.hp` | synthesised engine, wind and boost over an SDL3 stream |
| `main.blood` | `main.cp` | CLI and the SDL3 window loop |

Not ported: the original's WebGL2 shaders and lighting model (replaced by a
software rasteriser with flat shading and fog), its pre-race films, driver
portraits/people, and its recorded voices and music (replaced by synthesis).
Gamepad and touch input are replaced by keyboard.

## Why C+

The game keeps one object per idea and releases what it owns in `drop()`:
`Track` (circuit geometry and its corner table), `Machine` (per-tyre physics),
`Driver` / `Race` (20 cars and the rules), `TriMesh` (the generated world and
car meshes), `Game` (modes and sessions), `Audio` (the SDL3 stream), and
`Stage` (`src/stage.hp`: window, renderer, texture and keyboard). The port is
compiled in the default safe Modern C+ mode (`c+ build`, no `--legacy-c`):
classes with methods, `std::vector`, `std::string`, bounds-checked indexing.

## Build and run

```sh
./build.sh                    # c+ build --release, SDL3 linked (macOS / Linux)
./build.ps1                   # Windows: set SDL3_DIR at an SDL3 devel tree
./bin/formula-cplus           # SDL3 window: title, garage, race
./bin/formula-cplus --help    # every flag
```

Window/input/audio library: **SDL3** (`brew install sdl3` on macOS,
`apt-get install libsdl3-dev` on Linux, SDL3 devel on Windows). Headless modes
need no display and no SDL at all.

### Controls

| Key | Action |
| --- | --- |
| `W` / `S` or `↑` / `↓` | throttle / brake |
| `A` / `D` or `←` / `→` | steer |
| `Shift` | ERS boost |
| `C` | camera: chase, far chase, helmet |
| `P` | call the pit |
| `R` | reset the car onto the track |
| `Enter` | start / confirm (menus) |
| `Esc` | pause / back |

Garage: `↑`/`↓` pick a row, `←`/`→` change it — session (grand prix, season,
time trial), circuit, team, rival level, assists (full, braking only, none).

### Headless modes (deterministic, JSON on stdout)

```sh
./bin/formula-cplus --selftest                          # circuits, race, wear, pit, championship, render
./bin/formula-cplus --auto race --circuit 2             # one 20-car AI race
./bin/formula-cplus --auto race --circuit 0 --laps 2 --seed 42
./bin/formula-cplus --championship --seed 1513969       # five-round table
./bin/formula-cplus --frames 2 --warmup 700 --circuit 0 --ppm bastion.ppm
./bin/formula-cplus --frames 2 --screen garage --circuit 0 --ppm garage.ppm
./bin/formula-cplus --bench 300 --circuit 4             # ms/frame, fps
SDL_VIDEODRIVER=dummy ./bin/formula-cplus --seconds 1 --shot win.ppm --mute
```

## Browser build (WASM)

![formula-cplus 3D race in the browser canvas](../../docs/screenshots/formula-cplus/formula-wasm.png)

The same 3D game runs in the browser canvas player
(`web/index.html?app=formula`). `web/build-wasm.sh formula` lowers
`wasm/formula_core.cp` — which includes `src/ui.hp`, the same `game.hp`,
`world.hp`, `render.hp`, `physics.hp`, `race.hp` tree the native binary uses,
without the SDL3 window (`stage.hp`) and audio (`audio.hp`) layer — and links
it with `wasm/formula_wasm.cp` and the freestanding shim for
`clang --target=wasm32`. The wrapper maps the browser key bitmask onto the
native `Pad` (same controls as above: W/S or arrows, Shift boost, C camera,
P pit, R reset, F assists, Esc pause) and blits the 960x540 software
framebuffer to the canvas, so the 3D chase camera, 20-car grid, five B-L-O-O-D
circuits and HUD are the native renderer. Native-only in the browser: the SDL3
audio stream (the game is silent there) and resizing (the canvas stays
960x540).

```sh
web/build-wasm.sh formula     # rebuild web/wasm/formula.wasm + bundle.js
```

## Tests

```sh
python3 -m unittest discover -s tests/formula-cplus -v
```

Nine end-to-end tests drive the built binary: the selftest, the five circuit
layouts and their deterministic frames, a 20-car race on every circuit, race
determinism, the five-round championship, PPM snapshots of the race and the
garage, the benchmark, the Modern-C+-only source checks, and the SDL3 window
loop under `SDL_VIDEODRIVER=dummy`. See
[tests/formula-cplus/README.md](../../tests/formula-cplus/README.md).

## Benchmark

Measured on this Apple Silicon MacBook Pro (arm64, macOS) with the release
binary, `--bench 300` per circuit, 20 cars, 3D view at 768x432 upscaled to
960x540 with the HUD at 960x540:

| Circuit | ms / frame | fps | render ms | physics ms |
| --- | ---: | ---: | ---: | ---: |
| Bastion | 12.48 | 80.1 | 12.45 | 0.026 |
| Lionheart | 11.22 | 89.1 | 11.19 | 0.030 |
| Obsidian Bay | 12.51 | 79.9 | 12.48 | 0.037 |
| Oldwood | 10.54 | 94.9 | 10.51 | 0.028 |
| Dominion | 7.48 | 133.7 | 7.45 | 0.034 |

Mean 95.5 fps, binary 451,456 bytes, peak RSS 15.9 MB. Physics is ~0.03 ms a
frame (20 cars x 4 tyres); the software rasteriser is the frame. The earlier
top-down formula-cplus measured 257–300 fps; a real 3D camera and 75k–127k
triangles per view are slower. Full output:
[benchmarks/formula-cplus/results.md](../../benchmarks/formula-cplus/results.md).

## Credit

Original game, design, code and constants by **robzilla1738**
([Formula-Blood](https://github.com/robzilla1738/Formula-Blood), MIT). This
port keeps its geometry, physics constants, team and driver names, and race
rules.
