# cmc tests

End-to-end tests for `apps/cmc`, the Midnight Commander-style dual-pane file manager written in
Modern C+.

```sh
bash apps/cmc/build.sh --release          # once, to produce apps/cmc/bin/cmc
python3 -m unittest tests/cmc/test_cmc.py # 84 tests, ~20 s
```

`test_cmc.py` is standalone `unittest` (no pytest dependency, no network). Every test builds a
fresh temporary fixture tree and drives the real binary; nothing is mocked.

## What is covered

| Group | Count | Examples |
| --- | ---: | --- |
| CLI contract | 11 | `--help`, `--version`, `--selftest` (14 checks), unknown option exits 2, bad `--width`, missing directory, no tty refused, unknown script token |
| Frame rendering | 7 | dual-pane layout, exact frame dimensions, ordering, sizes and item count, ANSI snapshot, small-terminal message, UTF-8 names |
| Operations | 13 | F7 mkdir (incl. nested, Esc cancel), F5 copy file / tree / marked set, overwrite Yes-No and Yes-No-All, F6 move, F8 delete and cancel, nothing-selected refusal |
| Navigation, menus and filtering | 15 | sort by size, reverse sort, hidden toggle, glob filter and clear, Ctrl-S search, marks, select/unselect/invert by mask, swap panels, help overlay, menus |
| Viewer | 4 | F3 open and quit, hex toggle, `/` search and `n`, large-file scrolling |
| Editor | 5 | insert and save, Enter/Backspace/Delete, modified-quit prompt, find and goto, Ctrl-K line cut |
| Archives | 4 | zip browse and view, zip extract, tar and tar.gz, leaving an archive with Left |
| Hotlist and command line | 3 | default entries and add, delete entry, `cd` / `mkdir` / `quit` and shell refusal |
| Negative paths | 16 | permission denied (mkdir, delete, copy target), copy onto itself, directory into its own subtree, missing destination, viewing or editing a directory, read-only save, editing an archive entry, corrupt archive, delete/move inside an archive, `cd` to a file, search miss, headless shell |
| Real pty sessions | 6 | boot + quit restores the terminal, mkdir/copy/delete flow, view and edit, Tab panel switch, archive browse, SIGINT restores the terminal |

The pty tests allocate a real pseudo-terminal, feed keystrokes through it, and parse the output
with a small ANSI terminal emulator (cursor positioning, SGR, erase) so assertions are made on
the final screen text rather than on raw bytes.

## Layout

| File | Role |
| --- | --- |
| `test_cmc.py` | all 84 tests, the fixture builder, the `cmc` script runner and the pty ANSI emulator |

Screenshots and benchmark fixtures for the app live in `benchmarks/cmc/`.
