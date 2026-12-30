# pomodoro tests

End-to-end tests for the Modern C+ pomodoro timer (`apps/pomodoro`). Zero
third-party dependencies; screenshots are decoded by a tiny inline PNG reader.

```sh
python3 -m unittest discover -s tests/pomodoro -v
```

The suite builds `apps/pomodoro/build.sh` when `bin/pomodoro` is missing and
runs the release binary headlessly with `SDL_VIDEO_DRIVER=dummy` (audio is
muted in headless modes).

| Test | Scope |
| --- | --- |
| `test_selftest_passes` | `--selftest`: 10 checks — MM:SS format, focus completion → short break + session count, 4th focus → long break, long break → focus, +1 min, reset, stopwatch tick, chime sample bounds |
| `test_help_lists_flags` | `--help` documents all flags |
| `test_mode_switch_tabs` | scripted clicks on Focus/Short/Long/Watch tabs emit STATE for 05:00, 15:00, stopwatch, 25:00 |
| `test_start_pause_tick_and_reset` | Start ticks the countdown, Pause freezes it, Reset returns to 1500 s |
| `test_add_minute_and_next_mode` | `+1 Min` → 1560 s; `Next Mode` cycles Focus → Short Break |
| `test_keyboard_space_and_r` | Space toggles running, R resets |
| `test_demo_screenshot_png` | 420×520 PNG with the red focus progress ring visible on the dark background |
| `test_mode_switch_script_screenshot` | scripted Watch + Start session renders the yellow stopwatch accent |
| `test_bench_json` | `--bench 40` emits a JSON row with fps > 0 |
| `test_dist_binary_exists` | `dist/pomodoro-macos-arm64` is present on arm64 macOS |
