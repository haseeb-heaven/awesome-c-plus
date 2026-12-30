# e-journal tests

End-to-end tests for the Modern C+ journal app (`apps/e-journal`). Zero
third-party dependencies; screenshots are decoded by a tiny inline PNG reader.

```sh
python3 -m unittest discover -s tests/e-journal -v
```

The suite builds `apps/e-journal/build.sh` when `bin/e-journal` is missing and
runs the release binary headlessly with `SDL_VIDEO_DRIVER=dummy`, using a
temporary `--db` file and working directory for persistence/backup tests.

| Test | Scope |
| --- | --- |
| `test_selftest_passes` | `--selftest`: 22 checks — demo seed, tag normalisation + dedupe, case-insensitive search, tag filter, UTC timestamps (incl. epoch), atomic save/load round-trip (title, multi-line body, theme, next_id), corrupt JSON rejection, word count, ellipsis, editor insert/newline/backspace/undo |
| `test_help_lists_flags` | `--help` documents all flags |
| `test_demo_screenshot_theme_colors` | 1020×660 PNG with warm theme background/sidebar and the rust accent `+ New Entry` button |
| `test_theme_switch_clicks` | clicking Dark / Slate / Forest / Warm updates the STATE theme |
| `test_theme_switch_changes_pixels` | clicking Dark repaints the background to rgb(21,20,25) |
| `test_open_entry_and_filter_search` | typing `Cedar` in the search field narrows visible entries to 1; backspacing restores 4 |
| `test_tag_pill_filter` | clicking the `goose` pill filters to 1 entry; `All` restores 4 |
| `test_select_entry_loads_editor` | clicking the second entry card loads its id 3 and title into the editor |
| `test_new_entry_save_persists_json` | New Entry → type title/tags/multi-line body (Enter) → Save: 5 entries, id 5 at the top of the JSON db, tags normalised `alpha, beta`, body with newline, revision 1, notice "Saved to local journal." |
| `test_save_requires_title` | saving an untitled draft keeps 4 entries, shows the validation notice, writes no db |
| `test_edit_existing_save_updates_revision` | appending to the title marks dirty, Save clears dirty and bumps revision 3 → 4 in the db |
| `test_duplicate_and_confirmed_delete` | Duplicate adds `(Copy)` (5 entries), Delete → Cancel keeps 5, Delete → Confirm Delete removes it (4 entries, "Entry deleted.") and persists |
| `test_settings_export_and_import_backup` | Settings view: Forest theme, Export JSON Backup writes `e_journal_backup.json` (4 entries, forest); delete one entry then Import restores 4 |
| `test_scripted_screenshot_after_new_entry` | scripted draft `Draft Title` renders a valid 1020×660 PNG and STATE shows dirty |
| `test_bench_json` | `--demo --bench 40` emits a JSON row with fps > 0 |
| `test_dist_binary_exists` | `dist/e-journal-macos-arm64` is present on arm64 macOS |
