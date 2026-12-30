# sky-dash tests

End-to-end tests for `games/sky-dash` (Modern C+ port of the awesome-goose 2D
endless rooftop runner).

```sh
python3 -m unittest tests/sky-dash/test_sky_dash.py -v
```

Builds `games/sky-dash/bin/sky-dash` if missing (via
`games/sky-dash/build.sh`), then runs it headlessly — no window or network
needed.

| Test | What it proves |
| --- | --- |
| `test_selftest_passes` | the in-binary `--selftest` (21 checks: rooftop layout/gap 82, double jump -585/-540 and no third jump, slide hitbox 24, air fast-fall 520, coin/shield pickup, shield absorbs a laser for 1 s, laser without shield ends the run, gap fall, scoring/speed formulas, speed cap 620, demo autopilot survival, determinism) and the Goose `--test` spelling |
| `test_help_mentions_modes` | `--help` lists `--selftest`, `--bench`, `--shot`, `--screenshot`, `--demo` |
| `test_bench_json_and_speed` | `--bench 120` returns a JSON row with frames, ms/frame, fps > 60, frame hash, score > 0 and best == score |
| `test_bench_is_deterministic` | two identical demo benchmarks produce the same frame hash, score and distance |
| `test_demo_shot_state_and_ppm` | the original's `--demo` at frame 150: score 340, distance 68.2, best 340, and a real 960x540 P6 PPM (deterministic hash across runs) |
| `test_png_screenshot` | `--screenshot out.png` writes a valid 960x540 PNG (IHDR checked) |
| `test_jump_slide_and_pause_input` | SPACE jumps (jumps_left 1, rising vy), holding S slides (slide_t > 0.3, on ground), held jump fires without re-arming, P pauses in place (distance 0), R unpauses and the run advances |
| `test_falling_into_a_gap_ends_the_run` | with no input the runner misses the first gap -> game over |
| `test_screenshots_present` | the committed screenshots under `docs/screenshots/sky-dash/` are 960x540 PNGs |
| `test_release_dist_binary` | `dist/sky-dash-macos-arm64` is executable and passes its 21-check selftest (macOS arm64) |
