# retro-maze-3d tests

End-to-end tests for `games/retro-maze-3d` (GameBoy-green first-person maze (32x32) with stamina, countdown and menu screens).

```sh
python3 -m unittest tests/retro-maze-3d/test_retromaze3d.py -v
```

Builds `games/retro-maze-3d/bin/retro-maze-3d` if missing (via `games/retro-maze-3d/build.sh`) and runs it headlessly — no window or network needed.

| Test | What it proves |
| --- | --- |
| `test_selftest_passes` | the in-binary `--selftest` proves the deterministic rules, sound events, win/lose paths and renderer (16 checks) |
| `test_bench_json_and_renderer_speed` | `--bench N` returns a JSON row with frames, ms/frame, fps, a non-zero frame hash and runs above 60 fps |
| `test_bench_is_deterministic` | two identical scripted runs produce the same frame hash and game state |
| `test_shot_writes_ppm_frame` | `--shot` writes a 640x480 binary P6 PPM frame with real drawn content |
| `test_help_mentions_modes` | `--help` lists the headless modes |
| `test_release_dist_binary` | `dist/retro-maze-3d-macos-arm64` exists and passes its selftest (macOS arm64) |
