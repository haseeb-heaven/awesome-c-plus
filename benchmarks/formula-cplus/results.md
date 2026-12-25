# formula-cplus benchmark results

Measured on this Apple Silicon MacBook Pro (arm64, macOS) with the release
binary (`c+ build --release`), headless `--bench 300 --circuit C` per circuit:
20-car per-tyre physics at a fixed 1/60 s step + the software 3D renderer for
a chase-camera frame, no window. The 3D view is rasterised at 768x432 and
upscaled to 960x540; the HUD is drawn at 960x540. Reproduce with
`python3 benchmarks/formula-cplus/bench.py 300`.

| Circuit | ms / frame | fps | render ms | physics ms | world triangles | cars | scene hash |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| BASTION | 12.48 | 80.1 | 12.45 | 0.026 | 82,660 | 6,880 | eed204fe |
| LIONHEART | 11.22 | 89.1 | 11.19 | 0.030 | 127,306 | 6,880 | b106fbbe |
| OBSIDIAN BAY | 12.51 | 79.9 | 12.48 | 0.037 | 211,680 | 6,880 | 4564916b |
| OLDWOOD | 10.54 | 94.9 | 10.51 | 0.028 | 138,434 | 6,880 | 135f7cbc |
| DOMINION | 7.48 | 133.7 | 7.45 | 0.034 | 83,204 | 6,880 | 5ae5f3b6 |

- **Mean 95.5 fps**, range 79.9–133.7 fps. Back-to-back runs on this machine
  vary by about ±15% (an earlier run of the same binary: mean 101.4 fps,
  range 81.8–126.4), so read these as indicative, not exact.
- **Physics is ~0.03 ms a frame**: 20 cars x 4 contact patches, downforce,
  drag, wear, AI and race rules cost almost nothing. The frame is the
  rasteriser: 75k–212k triangles projected, clipped, z-buffered and fogged
  into 768x432 pixels on one core.
- **Release binary**: 451,456 bytes (441 KB). **Peak RSS**: 15.9 MB (a
  `--frames 30` run under `/usr/bin/time -l`).
- World triangle counts are the scene as built per venue (road, kerbs,
  run-off, walls, terrain, gantries, pits, grandstands, mountains and the
  venue's own scenery); only triangles inside the camera's distance are
  rasterised, which is why Obsidian Bay's 212k world still runs at 80 fps.

## Against the previous top-down formula-cplus

The earlier top-down game (960x600, ~490 track quads and 20 car sprites)
measured 257–300 fps, 3.33–3.89 ms/frame. This 3D build is **slower** — about
3x — because the frame now draws a real chase-camera view: 75k–212k triangles
with a z-buffer, fog and a full 3D car per competitor, not 490 quads. The
trade is the original game's presentation: five circuits whose outlines spell
B L O O D, a 3D world per venue and a 3D car in the foreground.

## Methodology notes

`--bench N` runs N frames of `game_update(1/60)` + `game_render()` with the
default seed and reports the wall-clock average in JSON. `bench.py` runs it for
every circuit, reads the binary's own `render_ms` and `physics_ms` timers, and
measures binary size and peak RSS. Numbers include the HUD, minimap,
leaderboard and text. No window, no GPU, no audio is involved in `--bench`.
