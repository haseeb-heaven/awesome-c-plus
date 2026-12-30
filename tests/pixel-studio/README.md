# pixel-studio tests

End-to-end tests for the Modern C+ pixel studio (`apps/pixel-studio`). Zero
third-party dependencies; screenshots and exports are decoded by a small
inline PNG reader (`zlib`).

```sh
python3 -m unittest discover -s tests/pixel-studio -v
```

The suite builds `apps/pixel-studio/build.sh` when `bin/pixel-studio` is
missing and runs the release binary headlessly with `SDL_VIDEO_DRIVER=dummy`.

| Test | Scope |
| --- | --- |
| `test_selftest_passes` | `--selftest`: 13 checks — sprite init, mirror-X brush + undo/redo, 256-cell flood fill, PPM header/size, 16x RGBA upscale, export path rules, PPM + PNG file writes |
| `test_help_lists_flags` | `--help` documents all flags |
| `test_startup_state` | `run state` reports the 16×16 mascot, Brush tool, 1px, `#F97316`, 256 painted cells |
| `test_tool_and_option_buttons` | scripted clicks switch Brush/Eraser/Fill/Eyedropper, 1px/2px, Mirror X on/off |
| `test_grid_toggle_and_canvas_sizes` | Grid overlay toggles; 24x24 / 16x16 buttons resize and push history snapshots |
| `test_palette_selection_and_eraser_reset` | palette swatches update the hex colour; choosing a swatch leaves Eraser |
| `test_rgb_slider_drag` | dragging the Red/Green sliders sets the channel to the expected range |
| `test_paint_drag_undo_redo` | Clear → 0 cells; down/move/up stroke paints 2 cells; Undo/Redo restore the exact hash |
| `test_mirror_x_brush_symmetry` | Mirror X paints 2 cells; 2px + Mirror paints an 8-cell mirrored block |
| `test_flood_fill_and_picker` | flood fill paints 256 and 576 cells (16×16, 24×24) with status text; Undo clears it |
| `test_eyedropper_picks_pixel_colour` | Eyedropper picks `#1E293E` and `#EF4444` from the sprite and returns to Brush |
| `test_eraser_removes_painted_cells` | Eraser removes a previously painted cell |
| `test_sprite_preset_restores_mascot` | Goose Sprite reloads the exact original pixel hash |
| `test_undo_at_oldest_and_redo_at_newest_are_noops` | history bounds do not move |
| `test_export_dialog_png_16x` | Export... dialog → Current Folder → typed suffix → Save Now writes a 256×256 PNG |
| `test_export_dialog_png_1x_and_ppm` | PNG (1:1) writes 16×16; PPM (P6) writes header + 768-byte payload; Close dismisses |
| `test_escape_closes_dialog_then_quits` | first Escape closes the dialog, second quits the app |
| `test_scripted_shot_after_interaction` | scripted edits + `shot FILE` produce a non-blank 980×640 PNG |
| `test_demo_screenshot_png` | `--demo --frames 3 --shot` writes a 980×640 PNG with red cap / orange pixels on the dark background |
| `test_export_test_flag` | `--export-test FILE` writes a 256×256 PNG without a window |
| `test_bench_json` | `--bench 40` emits a JSON row with fps > 0 |
| `test_dist_binary_exists` | `dist/pixel-studio-macos-arm64` is present on arm64 macOS |
