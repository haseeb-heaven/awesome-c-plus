# neon-breakout tests

End-to-end tests for `games/neon-breakout` (Modern C+ port of the awesome-goose
2D GPU arcade breakout).

```sh
python3 -m unittest tests/neon-breakout/test_neon_breakout.py -v
```

Builds `games/neon-breakout/bin/neon-breakout` if missing (via
`games/neon-breakout/build.sh`), then runs it headlessly — no window or
network needed.

| Test | What it proves |
| --- | --- |
| `test_selftest_passes` | the in-binary `--selftest` (17 checks: 60-brick 6x10 grid, 2-hit armored rows, 50-point combo chain, paddle angle bounce, walls, lives -> GAME OVER, level clear + speed 365, demo AI, determinism, renderer) and that the Goose `--test` spelling works |
| `test_help_mentions_modes` | `--help` lists `--selftest`, `--bench`, `--shot`, `--screenshot`, `--demo` |
| `test_bench_json_and_speed` | `--bench 120` returns a JSON row with frames, ms/frame, fps > 60, frame hash, and the demo breaks bricks |
| `test_bench_is_deterministic` | two identical demo benchmarks produce the same frame hash, score and brick count |
| `test_demo_shot_state_and_ppm` | the original's `--demo` setup at frame 60: score 850, 51 bricks left, combo x4, and a real 800x600 P6 PPM (deterministic hash across runs) |
| `test_png_screenshot` | `--screenshot out.png` writes a valid 800x600 PNG (IHDR checked) |
| `test_launch_paddle_move_and_pause` | SPACE launches the ball, holding Right/Left moves the paddle 560 px/s and clamps it at 73/727, the unlaunched ball follows the paddle, SPACE pauses a live game in place |
| `test_level_speed_scales_with_level` | the demo starts at level 1 |
| `test_screenshots_present` | the four committed screenshots under `docs/screenshots/neon-breakout/` are 800x600 PNGs |
| `test_release_dist_binary` | `dist/neon-breakout-macos-arm64` is executable and passes its 17-check selftest (macOS arm64) |
