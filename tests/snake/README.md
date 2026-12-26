# snake tests

End-to-end tests for `games/snake` (classic snake).

```sh
python3 -m unittest tests/snake/test_snake.py -v
```

Builds `games/snake/bin/snake` if missing (via `games/snake/build.sh`) and runs it headlessly — no window or network needed.

| Test | What it proves |
| --- | --- |
| `test_selftest_passes` | the in-binary `--selftest` proves the deterministic rules, sound events, win/lose paths and renderer (12 checks) |
| `test_bench_json_and_renderer_speed` | `--bench N` returns a JSON row with frames, ms/frame, fps, a non-zero frame hash and runs above 60 fps |
| `test_bench_is_deterministic` | two identical scripted runs produce the same frame hash and game state |
| `test_shot_writes_ppm_frame` | `--shot` writes a 700x560 binary P6 PPM frame with real drawn content |
| `test_help_mentions_modes` | `--help` lists the headless modes |
| `test_release_dist_binary` | `dist/snake-macos-arm64` exists and passes its selftest (macOS arm64) |
