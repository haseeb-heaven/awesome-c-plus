# doom-cplus

**The real DOOM, in Modern C+.** This is a working port of DOOM (shareware
Episode 1, *Knee-Deep in the Dead*) to Modern C+: the ported 2,359-line engine
from [R44VC0RP/bloom](https://github.com/R44VC0RP/bloom) (BLOOM, GPL-2.0)
renders the original 320×200 software framebuffer with BSP walls, textures,
flats, sprites, monsters, weapons, doors, lifts, switches, automap, status bar
and menus, and plays the 35 Hz stereo FM-synth music and sound effects from the
WAD's MUS/GENMIDI data. An SDL3 host (`src/doom.cp`) opens the window, streams
the audio and feeds keyboard/mouse input.

![doom-cplus title screen](../../docs/screenshots/doom-cplus/doom-title-menu.png)
![doom-cplus E1M1 gameplay](../../docs/screenshots/doom-cplus/doom-e1m1-gameplay.png)
![doom-cplus automap](../../docs/screenshots/doom-cplus/doom-automap.png)

## Play in the browser

The same pure engine (`src/doom_engine.cp`, no SDL) is compiled to
WebAssembly and runs in the showcase player:

- Hosted: <https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=doom>
- Local: `python3 -m http.server 8000 -d web`, then open
  <http://127.0.0.1:8000/index.html?app=doom> (or the gallery at
  `web/showcase/` → doom-cplus → **Run in browser**).
- Rebuild: `./web/build-wasm.sh doom`.

`wasm/doom_wasm.cp` is the wasm host: it runs the engine at 35 Hz from the
canvas frame callback, maps keyboard bits and streams the engine's 1260-frame
stereo audio blocks through WebAudio. The shareware WAD ships as a static
file at `web/wasm/doom1.wad`; the page fetches it and writes it straight into
the engine's WAD buffer (`cp_wad_ptr()` / `cp_load_wad()`) so
`web/wasm/doom.wasm` stays **66 KB**. Because of that fetch, DOOM needs an
HTTP server rather than `file://`.

Controls: `WASD` / arrows move and turn, `A` / `D` strafe, `Ctrl` or `Enter`
fires and confirms, `Space` uses doors and switches, `Tab` toggles the
automap, `Shift` walks slowly. Press `Enter` on the title screen, pick a
skill and `Enter` again to start E1M1.

![doom-cplus in the browser: title screen](../../docs/screenshots/doom-cplus/doom-browser-title.png)
![doom-cplus in the browser: E1M1 gameplay](../../docs/screenshots/doom-cplus/doom-browser-e1m1.png)

## Credits and licence

- Engine ported from **R44VC0RP/bloom** — https://github.com/R44VC0RP/bloom —
  Copyright (c) R44VC0RP and BLOOM contributors, licensed under
  **GNU GPL-2.0**. The port keeps the same licence; see [LICENSE](LICENSE) and
  [NOTICE](NOTICE), both included verbatim from the original C+ port.
- **DOOM and `doom1.wad` belong to id Software.** This project is not
  affiliated with or endorsed by id Software or the BLOOM authors.
- `src/doom_engine.cp`, `src/doom_engine.h` and `src/doom.cp` are imported
  verbatim from `app/doom` on the `develop` branch of
  [haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus).

## What is inside

| File | Role |
| --- | --- |
| `src/doom_engine.cp` | The ported engine: WAD loading, BSP renderer, palettes, colormaps, sprites, map loader, monsters, weapons, pickups, doors/lifts/stairs/switches/teleporters/secrets, light flicker, automap, screen melt, FM audio synth and MUS sequencer, status bar, menus and intermission. |
| `src/doom_engine.h` | Small C ABI between engine and host (`doom_load_wad`, `doom_tick`, `doom_framebuffer`, `doom_audio`, stats, save/restore, bot driver). |
| `src/doom.cp` | SDL3 host: 320×200 framebuffer scaled to the window, 44.1 kHz stereo audio stream, keyboard/mouse controls, deterministic `--proof` / autoplay mode. |

Feature parity with BLOOM:

- **All nine shareware maps** (E1M1–E1M9) load and play: things, sectors,
  lines, sides, textures, flats and sky.
- **Monsters** (zombiemen, shotgunners, imps, demons, spectres, barons),
  hitscan and projectile attacks, drops, infighting, pain/death animations.
- **Weapons** (fist, pistol, shotgun, chaingun, rocket launcher, chainsaw),
  ammo, armour, health, keys, powerups and backpacks.
- **Doors, lifts, stairs, switches, teleporters, secrets** and light flicker
  driven by the WAD's line specials.
- **Automap** (Tab / M), screen melt, status bar, title/skill menu,
  intermission and ending screens.
- **Sound** — sound effects and the FM score synthesised from the WAD's
  GENMIDI instruments and MUS lumps at 35 Hz stereo (1260 frames per tic).

Known differences (inherited from BLOOM): no saves, pickup messages, cheats
or Nightmare respawns; recorded DOOM demos do not play; only the shareware
episode is present; movement and combat are close to the original but not
identical.

## Getting `doom1.wad`

The game needs the original **shareware `doom1.wad`, v1.9**:

- Size: **4,196,020 bytes**
- MD5: **`f0cefca49926d00903cf57551d901abe`**

The native build embeds no id Software data and expects a `doom1.wad` you
supply. The browser player ships the freely redistributable shareware WAD as
a static asset at `web/wasm/doom1.wad` (same size and MD5), so it needs no
download. It is freely redistributable shareware; download it from a public
shareware mirror, for example:

```sh
curl -fL -o games/doom-cplus/doom1.wad https://silicon-pirates.com/doom/doom1.wad
md5 -q games/doom-cplus/doom1.wad   # macOS: f0cefca49926d00903cf57551d901abe
md5sum games/doom-cplus/doom1.wad   # Linux: same hash
```

The binary looks for `doom1.wad` in the current directory, `app/doom/doom1.wad`,
`../doom1.wad`, then `$DOOM_WAD`, and also accepts `--wad PATH`. Without a WAD
it prints a `DOOM_CPLUS SKIP` message and exits with code 3.

## Build

```sh
./games/doom-cplus/build.sh        # macOS / Linux: c+ build --release, SDL3 via pkg-config or /opt/homebrew
./games/doom-cplus/build.ps1       # Windows: c+ build --release, set SDL3_DIR
```

`build.sh` compiles the same flags as the original port
(`c+ build src/doom.cp src/doom_engine.cp --release --default --no-werror
--sanitize=none`), links SDL3 through `pkg-config sdl3`
(`brew install sdl3` / `apt-get install libsdl3-dev`, falling back to
`/opt/homebrew/lib`), writes `bin/doom-cplus` and stages the release binary at
`dist/doom-cplus-macos-arm64` on macOS.

The C+ compiler is resolved from `$HOME/.capy/work/cplus-sdk/bin/c+`, then
`$CPLUS_BIN`, then `PATH`.

## Run

```sh
cd games/doom-cplus
./bin/doom-cplus --wad /path/to/doom1.wad     # interactive SDL3 window
./bin/doom-cplus --proof --steps 1000 --shot /tmp/doom.ppm   # deterministic bot run, no window
./bin/doom-cplus --proof --level 5 --steps 300              # load any map 1–9 with the bot
./bin/doom-cplus --proof --steps 400 --record /tmp/frames --rec-start 0 --rec-end 200
```

### Controls (same as BLOOM)

| Action | Keyboard / mouse |
| --- | --- |
| Move | `W` `A` `S` `D` (or `↑` `↓`) |
| Turn | Mouse or `←` `→` |
| Fire | Left click, `F` or `Enter` |
| Open doors / use switches | `Space` or `E` |
| Change weapon | `1`–`5` |
| Walk slowly | `Shift` |
| Automap | `Tab` or `M` |
| Quit | `Esc` or close the window |

## The C+ port

- `src/doom_engine.cp` is the Modern C+ translation of BLOOM's single-file C
  engine: fixed-size arrays for the WAD, vertices, sectors, segs, things and
  mobj pool, a software column renderer into a 320×200 RGBA framebuffer, and a
  1/35 s stereo float32 mix produced every tic from the WAD's MUS score and FM
  instrument bank.
- `src/doom.cp` is the new SDL3 host written for C+: one streaming texture
  scaled with nearest-neighbour filtering, an `SDL_AudioStream` for the 4410
  stereo frames per second, relative mouse turning, and a deterministic
  autoplay driver (`doom_bot_think`) that feeds real key bits into
  `doom_tick()` for the proof runs.
- The release build links only SDL3 and libSystem, and is **168,856 bytes
  (164.9 KiB)**. No DOOM data is embedded — everything comes from the user's
  `doom1.wad`.

## Tests

```sh
python3 -m unittest discover -s tests/doom-cplus -v
```

The suite builds the binary, checks the SKIP and non-IWAD paths, then runs the
deterministic proof against `doom1.wad`: 1000 tics on E1M1 with the bot
fighting (kills, non-silent FM audio, a 320×200 framebuffer with real pixels,
identical state across two runs), all nine maps loading and `--record` frame
dumps. The WAD is taken from `DOOM_WAD`, the project folder, the repo root or
`~/.capy/work/doom1.wad`, otherwise downloaded from a public mirror and
MD5-verified; offline, the WAD tests skip and build/startup/SKIP still run.
See [tests/doom-cplus/README.md](../../tests/doom-cplus/README.md).

## Benchmark

| Map | Tics | Wall time | Tics / second | Speed-up vs 35 Hz |
| ---: | ---: | ---: | ---: | ---: |
| E1M1 | 1000 | 820.5 ms | 1219 | 35× |
| E1M5 | 300 | 302.6 ms | 991 | 28× |
| E1M8 | 300 | 153.3 ms | 1957 | 56× |

Binary size 168,856 bytes; peak RSS 23,168 KiB (proof run) and 33,536 KiB
(SDL3 host). Full output and methodology:
[benchmarks/doom-cplus/results.md](../../benchmarks/doom-cplus/results.md).

## Screenshots

| Title screen | E1M1 in-game | Automap |
| --- | --- | --- |
| ![title](../../docs/screenshots/doom-cplus/doom-title-menu.png) | ![E1M1](../../docs/screenshots/doom-cplus/doom-e1m1-gameplay.png) | ![automap](../../docs/screenshots/doom-cplus/doom-automap.png) |

Captured from the running SDL3 window on macOS arm64 with the shareware
`doom1.wad`.

The browser build, captured in headless Chrome from `web/index.html?app=doom`:

| Browser title screen | Browser E1M1 |
| --- | --- |
| ![browser title](../../docs/screenshots/doom-cplus/doom-browser-title.png) | ![browser E1M1](../../docs/screenshots/doom-cplus/doom-browser-e1m1.png) |

## License

GPL-2.0. Original engine and assets: R44VC0RP/bloom (GPL-2.0), after DOOM by
id Software. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
