# DOOM (shareware, episode 1) — Modern C+ port of BLOOM

A working DOOM engine and game ported to Modern C+ from
[R44VC0RP/bloom](https://github.com/R44VC0RP/bloom), the 2,359-line Blood
rewrite of DOOM's shareware episode. The C+ engine renders the same 320×200
software framebuffer and produces the same 1/35 s stereo FM-synth audio; an
SDL3 host opens a window, plays the sound and feeds keyboard/mouse input.

BLOOM and DOOM are GPL-2.0 / id Software properties. See `NOTICE` and
`LICENSE`; DOOM and `doom1.wad` belong to id Software and this port is
unaffiliated with and not endorsed by them.

## What is ported

Source layout:

- `doom_engine.cp` — the ported engine (WAD loading, BSP renderer, palettes,
  colormaps, sprites, map loader, monsters, weapons, pickups, doors, lifts,
  switches, teleporters, secrets, automap, screen melt, FM audio synth and
  MUS sequencer, status bar, menus and intermission).
- `doom_engine.h` — small C ABI surface used by the host.
- `doom.cp` — SDL3 host: 320×200 framebuffer scaled to the window, 44.1 kHz
  stereo audio stream, bloom's controls, and deterministic proof/autoplay.
- `run.sh`, `proof.sh`, `capture.sh` — run, verify, and regenerate media.

Feature parity with BLOOM:

- All nine shareware maps (E1M1–E1M9) load and play: things, sectors, lines,
  sides, textures, flats and sky.
- Monsters (zombiemen, shotgunners, imps, demons, spectres, barons), hitscan
  and projectile attacks, drops, infighting, pain/death animations.
- Weapons (fist, pistol, shotgun, chaingun, rocket launcher, chainsaw),
  ammo, armour, health, keys, powerups and backpacks.
- Doors, lifts, stairs, switches, teleporters, secrets and light flicker,
  based on the WAD's line specials.
- Automap (Tab/M), screen melt, status bar, title/skill menu, intermission
  and ending screens.
- Sound effects and the FM score driven by the WAD's GENMIDI instruments and
  MUS lumps.

Known differences (inherited from BLOOM): no saves, pickup messages, cheats
or Nightmare respawns; recorded DOOM demos do not play; only the shareware
episode is present. As BLOOM's README notes, movement/combat are close to
the original but not identical.

Verified in this tree: all nine maps load and tick; the deterministic bot
plays map 1, kills monsters, takes damage/items and produces non-silent
audio/video for 1,000 tics in the proof run. Reaching the level exit,
intermission transition and episode ending with the bot is ported from
BLOOM but is not yet claimed as automated proof — manual play through the
first map's exit was not completed in this pass.

## Controls (same as BLOOM)

| Action | Keyboard / mouse |
|---|---|
| Move | WASD |
| Turn | Mouse or ←/→ |
| Fire | Left click, F or Enter |
| Open doors / use switches | Space or E |
| Change weapon | 1–5 |
| Walk slowly | Shift |
| Automap | Tab or M |

Arrow Up/Down also move forward/back. Esc closes the window.

## The WAD (not in the repository)

The game reads the original shareware `doom1.wad`, v1.9,
MD5 `f0cefca49926d00903cf57551d901abe`. It is **not** committed (it is listed
in `.gitignore`). Put it in `app/doom/doom1.wad` or set `DOOM_WAD` (or pass
`--wad PATH`). The game and proof script skip with a clear `SKIP` message when
it is absent.

## Build and run

```sh
./build.sh                           # builds bin/doom-bloom (needs SDL3 + libm)
./run.sh                             # run interactively with doom1.wad present
sh tests/proof.sh                    # deterministic proof; SKIPs without WAD

```

`./build.sh` compiles the same `--release --default --no-werror
--sanitize=none` flags as the other C+ apps and discovers SDL3 via
`pkg-config --cflags/--libs sdl3`.

## Proof and captured media

`tests/proof.sh` runs the engine headlessly (no fake input): the menu
prelude sends the same fire taps as the web page, then the engine's
autoplay driver feeds real key bits into `doom_tick` through the same path
as the keyboard. It checks the proof line, a captured 320×200 PPM frame,
sound production, and that maps 2–9 load. Measured output on this host:

```
DOOM_CPLUS proof tics=1000 frames=1000 map=1 mode=2 hp=100 kills=2/6 items=0 secrets=0 audio_peak=0.8819 audio_frames=996 ms=880.29 tps=1136.0 x=1519.8 y=-2543.9 a=-0.193
DOOM_CPLUS_TEST cases=15 pass=15 fail=0
```

- Committed screenshot: `screenshots/combat.png` (frame 45 of the proof
  recording, 640×400 nearest-neighbor upscale of the 320×200 buffer).
- Committed GIF: `screenshots/gameplay.gif` (100 frames, 17.5 fps, from tics
  700–899 of the same real run: movement, weapon fire, monster combat and
  HUD updates).
- `screenshots/doom.png` is the final proof frame.

The host binary also supports `--proof --steps N --level L --shot FILE
--record DIR --rec-start A --rec-end B`, and SDL headless smoke testing via
`SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./build/app/doom --frames 30`.

## License

GPL-2.0. Original engine and assets: R44VC0RP/bloom (GPL-2.0), after DOOM by
id Software. See `NOTICE` and `LICENSE`.
