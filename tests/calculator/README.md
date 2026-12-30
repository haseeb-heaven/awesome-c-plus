# calculator tests

End-to-end tests for the Modern C+ calculator (`apps/calculator`). Zero
third-party dependencies; screenshots are decoded by a tiny inline PNG reader.

```sh
python3 -m unittest discover -s tests/calculator -v
```

The suite builds `apps/calculator/build.sh` when `bin/calculator` is missing and
runs the release binary headlessly with `SDL_VIDEO_DRIVER=dummy`.

| Test | Scope |
| --- | --- |
| `test_selftest_passes` | `--selftest`: 12 arithmetic/state checks (128×4, sign, %, decimals, backspace, chained ops, div-by-zero + CE recovery) |
| `test_help_lists_flags` | `--help` documents all flags |
| `test_mouse_click_arithmetic` | scripted real mouse clicks on the 7, +, 8, = buttons → STATE shows `15`, `7 + 8 =` |
| `test_divide_by_zero_and_ce_recovery` | click 9 / 0 = → Error state, click CE → 0 |
| `test_keyboard_typing_and_enter` | typed `12*4` + Enter key → 48 |
| `test_keyboard_percent_and_backspace` | `25.5` → backspace → `5` → `%` → 0.255; backspace removes a digit |
| `test_sign_and_decimal_clicks` | `5.5`, `+/-`, `*`, `2`, `=` → `-11` |
| `test_clear_and_error_state` | `C` clears a divide-by-zero error back to `0` |
| `test_demo_screenshot_png` | 360×480 PNG, colour checks on the crimson C, amber /, emerald = buttons and the dark background |
| `test_scripted_click_screenshot` | scripted `1 2 * 3 =` session produces a frame with bright display text |
| `test_bench_json` | `--bench 40` emits a JSON row with fps > 0 |
| `test_dist_binary_exists` | `dist/calculator-macos-arm64` is present on arm64 macOS |
