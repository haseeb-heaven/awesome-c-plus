# last-drop tests

Builds `games/last-drop` (if needed) and runs the real binary end to end:

- `--selftest`: proves the ported stage tables (beat periods 112..152, spawn
  budgets, alive caps, intervals, stage names), the slingshot (pull 0.80 →
  7.52 m = 0.80*6.4+2.4), the heartbeat ring (off-beat release costs 1.6 blood,
  on-beat is perfect and free), drying out (1.5 + 0.12*stage blood/s, empty →
  DRIED UP), blood on kill (litres spilled, flood rise, orbs flying back), the
  flood heightfield spreading and conserving volume, the surge bar + full-pull
  tsunami in FLOOD, the three bosses in order (THE SPINE 26 segments → THE
  NEEDLE → THE HEART), the heart kill → YOU ARE THE FLOOD, the bot playing the
  loop, a deterministic 960×600 3D frame, the procedural soundtrack (deterministic,
  escalating, 16 s WAV) and the 11-voice SFX palette.
- deterministic `--frames` runs (JSON summary: stage, boss, blood, kills,
  litres, surge, pull, flood max/avg/total, frame + state hash), checked to
  agree across three runs and to be mid-pull at frame 120.
- the deterministic bot clearing the whole game to THE HEART in 5200 frames.
- `--audio out.wav` soundtrack validation (16 s stereo 22.05 kHz, escalating
  intensity) and the `--ppm` frame dump (real 3D frame with many colours).
- headless SDL3 `Stage` window run with the dummy video driver.
- the core is Modern C+ (no SDL in `core.hp`, Stage class, no `--legacy-c`,
  `void drop(void)`) and contains the original's ported constants.
- the WebAssembly module (`web/wasm/last-drop.wasm`) pulled/released and stepped
  in Node.

```sh
python3 -m unittest discover -s tests/last-drop -v
```
