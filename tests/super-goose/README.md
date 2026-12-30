# super-goose tests

End-to-end tests for `games/super-goose` (Modern C+ port of the awesome-goose
Super Goose Bros platformer).

```sh
python3 -m unittest tests/super-goose/test_super_goose.py -v
```

Builds `games/super-goose/bin/super-goose` if missing (via
`games/super-goose/build.sh`), then runs it headlessly — no window or network
need.

| Test | What it proves |
| --- | --- |
| `test_selftest_passes` | the in-binary `--selftest` (73 checks: spawn ground/jump, `?`/`M` head-bonks, Golden Feather pickup + big form, enemy stomp bounce, 3-tile pipe jump apex, coyote time, all four worlds' layouts (flagpole, pipe heights, pit widths, checkpoints 51/52/53/59), world 1-2/1-3/1-4 pipe clearance runs, progression 1-1 -> 1-4 -> `won_game`, per-world retry, checkpoint respawn, atomic JSON save/load round-trip, corrupt save handling, big-form hit absorb, cliff-aware foes, demo controller 10 s, determinism, renderer) and the Goose `--test` spelling |
| `test_help_mentions_modes` | `--help` lists `--selftest`, `--bench`, `--shot`, `--screenshot`, `--demo`, `--play` |
| `test_bench_json_and_speed` | `--bench 120` returns a JSON row with frames, ms/frame, fps > 60, frame hash, world 1, demo score/coins |
| `test_bench_is_deterministic` | two identical demo benchmarks produce the same frame hash, score and hero x |
| `test_demo_shot_state_and_ppm` | the original's `--demo` at frame 240: score 1350, 8 coins, big form, hero at x 1054, and a real 960x540 P6 PPM (deterministic hash across runs) |
| `test_four_worlds_render_distinct_palettes` | `--world 1..4` each render a distinct frame with the demo HUD |
| `test_png_screenshot` | `--screenshot out.png --world 4` writes a valid 960x540 PNG (IHDR checked) |
| `test_play_saves_and_resumes_at_checkpoint` | headless `--play 1800 --demo --save` clears world 1-1, writes the Goose-schema JSON (version, world_num, unlocked_world, checkpoint, score, coins, big), and a second `--play 1` resumes at the checkpoint tile (px 52 \* 36) with the saved score/coins/big |
| `test_corrupt_save_is_ignored` | a truncated save JSON is ignored: default world 1, no checkpoint, no crash |
| `test_shot_never_touches_the_default_save` | `--shot`/`--demo` runs do not write `~/.cplus_super_goose_save.json` |
| `test_screenshots_present` | the committed screenshots under `docs/screenshots/super-goose/` are 960x540 PNGs |
| `test_release_dist_binary` | `dist/super-goose-macos-arm64` is executable and passes its 73-check selftest (macOS arm64) |
