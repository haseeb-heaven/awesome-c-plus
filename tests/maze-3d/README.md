# maze-3d tests

End-to-end tests for `games/maze-3d` (first-person 3D maze (16x16 raycaster)).

```sh
python3 -m unittest tests/maze-3d/test_maze3d.py -v
```

Builds `games/maze-3d/bin/maze-3d` if missing (via `games/maze-3d/build.sh`) and runs it headlessly — no window or network needed.

| Test | What it proves |
| --- | --- |
| `test_selftest_passes` | the in-binary `--selftest` proves the deterministic rules, sound events, win/lose paths and renderer (10 checks) |
| `test_bench_json_and_renderer_speed` | `--bench N` returns a JSON row with frames, ms/frame, fps, a non-zero frame hash and runs above 60 fps |
| `test_bench_is_deterministic` | two identical scripted runs produce the same frame hash and game state |
| `test_shot_writes_ppm_frame` | `--shot` writes a 800x560 binary P6 PPM frame with real drawn content |
| `test_help_mentions_modes` | `--help` lists the headless modes |
| `test_release_dist_binary` | `dist/maze-3d-macos-arm64` exists and passes its selftest (macOS arm64) |
