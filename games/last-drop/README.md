# last-drop

**You are the last drop of blood.** A faithful Modern C+ port of rohit's 52 KB
"Last Drop" ([buildwithblood.com/build/last-drop](https://buildwithblood.com/build/last-drop)):
a 3D arena slingshot where every kill spills and the arena floods in real time,
a heartbeat ring closes on you, you are always drying out, and three bosses come
in order — **THE SPINE**, **THE NEEDLE**, **THE HEART** — over a full
procedural soundtrack.

- Original: <https://buildwithblood.com/build/last-drop> by rohit (@rohit3a),
  source read from <https://krnl.studio/games/last-drop/play/last-drop.zip>
  (`index.html`, 51 KB of WebGL2 + an embedded 44 KB wasm module).
- Rebuild: Modern C+ only — default compiler mode, no `--legacy-c` — with the
  C+ stdlib `audio_device` / SDL3 `Stage` for the window, and the whole game
  (physics, flood, renderer, synth) in one platform-free `core.hp` that also
  lowers to WebAssembly.

The original page states the game in one line, and that is the design this port
keeps:

> "You are the last drop of blood. Everything you kill spills, and the arena
> floods. A 3D game in 30 KB, free in your browser."

![THE SPINE fight while the blood rises](../../docs/screenshots/last-drop/last-drop-spine.png)
![The FLOOD stage with the surge bar ready](../../docs/screenshots/last-drop/last-drop-flood.png)
![THE NEEDLE](../../docs/screenshots/last-drop/last-drop-needle.png)
![THE HEART](../../docs/screenshots/last-drop/last-drop-heart.png)
![YOU ARE THE FLOOD](../../docs/screenshots/last-drop/last-drop-win.png)

## How to play

| Input | Action |
| --- | --- |
| mouse drag (press, pull back from the drop, let go) | slingshot: the drop flies **away** from where you pulled |
| `W` `A` `S` `D` / arrows | aim direction while holding `SPACE` |
| `SPACE` (hold, release) | pull back to full, release to fling |
| `R` | restart |
| `Esc` | quit |

- **The beat ring** closes on you with every heartbeat. Let go as the ring
  touches the drop and the strike is **perfect**: it flies 30 % further, hits
  twice as hard and costs **no blood**. Any other release costs 1.6 blood.
- **You are always drying out**: 1.5 blood/s in the first stage, +0.12/s per
  stage. Empty = *DRIED UP*, run over. Kills drop blood that flies back to you;
  killing a boss refills 40.
- **Everything you kill spills.** Each kill pours litres into a live blood
  heightfield that spreads and merges every frame, and the arena floods in real
  time: the visible surface follows the pool, the drop floats on it, and the
  flood loudens the whole arena.
- **FLOOD (stage 5)**: kills fill the **surge bar**. Fill it, pull all the way
  back and let go to unleash the **tsunami**: a 0.9 s wave that flings you
  across the arena, drowning everything in a 8 m band.
- **Three bosses in order**: THE SPINE (26 segments that follow the head) →
  THE NEEDLE (aimed needles + a 10-way ring every third volley) → THE HEART
  (homing blood orbs and expanding shock rings). Kill the heart and the screen
  reads **YOU ARE THE FLOOD**.

## Reading the original: the logic this port carries

The original is one WebGL2 page driving a 44 KB wasm module. `ld_step(a, b, c,
d, dt, f, g, h)` is the whole game loop; `c` is the state block. The values
below were read out of the shipped module (`wasm-decompile` of the embedded
wasm) and the page's JS, and are the ones this port implements.

**Slingshot release, perfect window, blood cost** — `ld_step`:

```c
// perfect when the beat ring distance (i) is under 0.105 s
c[11] = (f * 6.4f + 2.4f) * select_if(1.3f, 1.0f, a = i < 0.105f);
if (eqz(a)) { c[10] = c[10] + -1.6f }     // non-perfect release costs 1.6 blood
```

**Press / release gating** — a release only fires when the pull is past 0.12
(`f = select_if(0.12f, 1.0f, c[0] == 2)`), and the surge bar (`c[35]`) at full
raises the tsunami event (14).

**Drying out** — `c[46] = select_if(e = c[46] + t * 0.45, 1.0, e < 1.0)`, the
dry-out ramp that drives the body shrinking; the blood volume itself is
`c[10] -= 1.6` on a release and restored toward 100 by kills.

**Kills spill litres, FLOOD floods fill the surge bar** — kill handler `f_o`:

```c
a[42] = a[42] + 1;                                 // kills
if (a[43] < a[42]) { a[43] = a[42] }               // best combo
a[41] = select_if(min(kills, 20.0), 20.0, kills < 20)
        * select_if(14.0, select_if(8.0, 5.0, kind == 2), kind == 3)
        * (a[14] + 1.0) + a[41];                   // litres
f_i(a, x, y + 0.3, z, ..., 8.0, ...);              // spill into the flood grid
if (a[27] == 4) { a[35] = min(a[35] + 0.045, 1.0) } // surge per kill in FLOOD
```

**The flood is a real heightfield** — `f_i` writes a 256×256 grid, `f_h` is the
spill radius in cells (`d * 8.533334 + 1`), the grid is 29.88 m across
(`-14.941406` origin, `0.117188 m` cells), and every frame the surface is
blended with its neighbours (`i + e < -0.11`). This port keeps a 48×48 grid
over 30 m, diffuses it every frame with a reflecting boundary (volume
conserved) and renders it as part of the floor mesh.

**Seven stages named by the original** — `['BLEED','THEM','BONE','THE SPINE',
'FLOOD','THE NEEDLE','THE HEART']`, stage counter `c[27] = 0..6`, with the
boss spawns `f_n(a, 5, 0, 26, -3, 1.5, 12)` (the spine, 26) and `f_n(a, 6, 0,
c[57], 0, 2.1, 16)` (the heart, 16). The per-stage tables, read from the data
segment at `1048596`, are ported exactly:

| Stage | Beat period (`1/60 s`) | Spawn budget | Alive cap | Spawn interval (s) |
| --- | ---: | ---: | ---: | ---: |
| 0 BLEED | 112 | 9 | 7 | 0.85 |
| 1 THEM | 120 | 16 | 11 | 0.62 |
| 2 BONE | 126 | 22 | 14 | 0.55 |
| 3 THE SPINE | 132 | 1 | 5 | 3.0 |
| 4 FLOOD | 146 | 120 | 58 | 0.11 |
| 5 THE NEEDLE | 138 | 1 | 6 | 2.6 |
| 6 THE HEART | 152 | 1 | 9 | 1.9 |

**The heartbeat** — the beat phase (`c[24]`), index (`c[25]`) and period
(`c[26]`, the table above) drive both the ring and the music: the page plays a
beat every `M[A+26] / 15` seconds and fires a note when the phase crosses
`.12*t`. This port advances `beat_phase += dt * beat_period / 60`, so the ring
closes for exactly one beat of the soundtrack, and releases the note/SFX on the
same beat.

**The soundtrack** — `ld_score(step, intensity)` returns a bitmask (1 kick,
2 snare, 4 hat, 8 open, 16 bass, 32 lead) plus packed bass and lead note
indices from the lead table `[12,0,0,10,0,0,8,0,0,7,0,8]` and the bass table
`[0,0,12,0,0,1,0,12,0,0,12,0,3,0,1,10]`; the page's WebAudio calls were
`De(0,1,1,r)`, `De(1,.32,1,r)`, `De(2,.34,1,r)`, `De(3,.6,1,r)`,
`De(4,.62,Le(a>>6&31),r)`, `De(5,.3,Le(a>>11&31),r)`. This port computes the
same score function and synthesizes those six voices sample by sample (kick,
snare, hat, open tick, saw+sub bass, square lead with echoes) plus a pad and
heartbeat sub, at the stage's beat period.

**HUD ids in the original** — `vol`, `litres`, `boss`/`bname`/`bhp`, `combo`,
`card`, `surge`/`stext`/`sbar`, `tip`, `go` ("Tap to start"), `snd`, `dl`,
`boot` ("sculpting bones"). The port's HUD keeps the same set: blood bar +
litres, boss name + health, chain, stage card, surge bar, stage tip, BPM pips
and the flood readout.

**Other page details kept** — the pointer is mapped to world space with
`Math.tan(.4)` (this port uses a matching 60° camera for the drag mapping), the
frame step is clamped `min(max(dt, .001), .033)`, and the arena reads on boot
with a "sculpting bones" progress line in the original (the port's stage card
takes that role).

### Where the port differs, honestly

- The original's 256×256 spill grid is 48×48 here (0.625 m cells) so the flood
  still merges in real time at 150 fps in a software renderer.
- The drop's blood is 60 at start and capped at 100; boss kill refills 40.
- Mob kinds follow the original's litre table (5 / 8 / 14 for the three kinds),
  with kind 2 the 2-hp skull and kind 3 the bone.
- Boss health follows the original's spawn constants (spine 26, heart 16); the
  needle is 16 here as well.
- The renderer is the port's own: a z-buffered, fogged, textured-by-light
  software triangle renderer (960×600), not WebGL2.

## Build and run

```bash
bash games/last-drop/build.sh                # c+ build --release -> games/last-drop/bin/last-drop
./games/last-drop/bin/last-drop              # SDL3 window, 960x600, the full game + music
./games/last-drop/bin/last-drop --auto default          # let the bot play
./games/last-drop/bin/last-drop --auto default --seconds 40 --shot out.ppm
```

Requirements: the C+ compiler (`c+`, v0.3.3-alpha) and SDL3. The Stage layer is
`src/stage.hp` (a Modern C+ class over SDL3) and the music/SFX stream through
the C+ stdlib `audio_device`; there is no C shim and no `--legacy-c`.

### Headless modes

```bash
./bin/last-drop --selftest                  # 14 checks: tables, slingshot, beat ring,
                                            # dry-out, blood on kill, flood merge, surge,
                                            # bosses in order, heart kill, bot, render,
                                            # soundtrack, wav, sfx
./bin/last-drop --frames 300                # one JSON line: stage, boss, vol, litres,
                                            # flood, surge, pull, hash, state_hash, fps
./bin/last-drop --frames 300 --ppm f.ppm    # screenshot of frame 300
./bin/last-drop --frames 1 --audio out.wav  # 16 s stereo soundtrack WAV (112→152 BPM)
./bin/last-drop --bench 600                 # deterministic benchmark JSON
```

`--frames` drives the deterministic bot (it aims, holds its pull, releases on
the beat), so the same frame count always produces the same state hash.

## Tests

```bash
python3 -m unittest discover -s tests/last-drop -v
```

`tests/last-drop/test_last_drop.py` builds the binary if needed and checks the
selftest, determinism of frames/state hashes, the bot clearing the game to THE
HEART, the WAV/PPM outputs, the bench, that the core is platform-free Modern C+
carrying the original's values, the SDL3 window under the dummy driver and the
WebAssembly module stepping in Node. Details in
[tests/last-drop/README.md](../../tests/last-drop/README.md).

## Benchmark

`python3 benchmarks/last-drop/bench.py` (Apple M-series arm64, release build):

| Frames | ms / frame | fps | frame hash |
| ---: | ---: | ---: | --- |
| 300 | 11.18 | 89.4 | `cb31a97b` |
| 600 | 12.20 | 82.0 | `c3b18bb3` |
| 1200 | 10.93 | 91.5 | `06a3f760` |

Simulation + 960×600 software 3D render + HUD, single thread, no GPU. See
[benchmarks/last-drop/results.md](../../benchmarks/last-drop/results.md).

## WebAssembly

The same `src/core.hp` lowers to `web/wasm/last-drop.wasm` (no platform
headers) and runs in the page's canvas:

```bash
bash web/build-wasm.sh --games-only
```

`games/last-drop/wasm/lastdrop_wasm.cp` exports `cp_init`, `cp_frame(dt, held,
pressed)`, `cp_drag(ax, az, down)`, `cp_fb`, `cp_w`, `cp_h`, `cp_hash` and the
HUD readouts `cp_stage`, `cp_blood`, `cp_kills`, `cp_litres`, `cp_flood`,
`cp_surge`, `cp_state`. Drag on the canvas to pull and release; on the keyboard
`W/A/S/D` aims and `SPACE` pulls/releases; `R` restarts.

## Layout

```
games/last-drop/
  src/core.hp        the whole game: 3D renderer, slingshot, beat ring, flood heightfield,
                     three bosses, procedural soundtrack and SFX (no platform includes)
  src/stage.hp       Modern C+ SDL3 window/input Stage class
  src/main.cp        native entry: Stage loop, C+ audio_device streaming, headless modes
  wasm/lastdrop_wasm.cp   wasm wrapper over the same core
  build.sh / build.ps1
  dist/last-drop-macos-arm64
```

Binary: `dist/last-drop-macos-arm64` is a 798 KB release build and
`web/wasm/last-drop.wasm` is 92 KB (the lowered core is 134 KB of C). The
original is 52 KB of WebGL2 page + 44 KB wasm; the size here is the SDL3 /
miniaudio runtime plus the software 3D renderer and the synth.
