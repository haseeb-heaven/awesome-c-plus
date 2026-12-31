# e-journal

Modern C+ desktop port of the Goose journal app
(`awesome-goose/src/gui/e_journal/e_journal.goose`, inspired by
haseeb-heaven/e-journal). A quiet, local-first notebook: search + tag pills +
entry list on the left, multi-line writing surface on the right, four calm
themes, atomic JSON storage and backup export/import.

![e-journal window in the Warm theme showing the Morning Notes entry](../../docs/screenshots/e-journal/e-journal.png)

## Features

- **Two-pane notebook layout** — top bar (entry count, Journal/Settings view
  switch, theme switcher, `+ New Entry`), 35% sidebar (search field, tag
  pills, entry cards) and 65% editor pane (title, tags, metadata line,
  multi-line body, action buttons) plus a bottom notice bar.
- **Four themes** — Warm, Dark, Slate and Forest with the exact Goose palettes
  (background, sidebar, field, text, weak text, accent, accent soft, hover,
  stroke, danger, success). The theme is saved with the journal and can be
  forced with `--theme`.
- **Undo-capable multi-line editor** — click to place the caret, type,
  Backspace/Delete, arrows, Home/End, Enter for new lines, and
  `Ctrl+Z` / `Cmd+Z` to undo (32 snapshots). Single-line title, tags and
  search fields share the same editor.
- **Live metadata** — word count, character count and a `Saved` / `* Unsaved`
  indicator that compares the editor against the stored entry; existing
  entries show `Updated: <UTC timestamp> (rev N)`.
- **Search & tag filter** — case-insensitive search across title, body and
  tags; tag pills (up to five, deduped) narrow the list; entries are shown
  newest-first.
- **Create / Edit / Save / Duplicate / Confirmed Delete** — `Save` validates a
  non-empty title, normalises tags (`a, b, a` → `a, b`), bumps `revision` and
  `updated_at`, and prepends new entries; `Duplicate` creates a `(Copy)`;
  `Delete` asks for a second click on `Confirm Delete`.
- **Atomic JSON persistence** — `{version, theme, next_id, entries[]}` written
  to a temp file then renamed; default path `~/.heaven_e_journal.json`,
  override with `--db`. Corrupt JSON is rejected cleanly with an error.
- **UTC timestamps** — `YYYY-MM-DD HH:MM:SS UTC` rendered from Unix seconds by
  a civil-date conversion (no locale dependency).
- **Settings view** — active theme + database path, the four Theme buttons,
  Export / Import JSON Backup (`e_journal_backup.json`) and About line.

## Build and run

Requires the C+ compiler (0.4.0-alpha), SDL3 (`brew install sdl3` on macOS,
`apt-get install libsdl3-dev` on Linux) and `clang` (for the vendored stb
object shipped with the C+ SDK).

```sh
./build.sh                  # -> bin/e-journal (+ dist/e-journal-macos-arm64)
./bin/e-journal             # opens the SDL3 window
./bin/e-journal --demo      # start from the 4 seeded demo entries without writing a db
```

On Windows, build under WSL2 with `bash apps/e-journal/build.sh` (see
`build.ps1`).

| Flag | Purpose |
| --- | --- |
| `--selftest` | run the 22 model/JSON/editor checks and exit |
| `--demo` | seed the 4 showcase entries and never write the db |
| `--db FILE` | JSON database path (default `~/.heaven_e_journal.json`) |
| `--theme warm\|dark\|slate\|forest` | force the starting theme |
| `--frames N` | render N frames then exit |
| `--shot FILE` | save the final frame as PNG |
| `--script FILE` | replay real input events from a script |
| `--bench N` | render N frames with vsync off and print a JSON timing row |

### Scripted session example

```text
click 896 27           # + New Entry
click 700 78           # title field
type "My New Entry"
click 700 117          # tags field
type "alpha, beta, alpha"
click 700 300          # body field
type "First line"
key enter
type "Second line"
click 451 585          # Save
wait 2
run state              # STATE {...,"entries":5,"selected":5,"title":"My New Entry",...}
```

## Browser (WebAssembly)

The same `src/main.cp` and shared `apps/common/cui.hp` toolkit also compile to
`web/wasm/e-journal.wasm` with `web/build-wasm.sh e-journal`: the lowered C runs
against the wasm SDL3 shim (`web/wasm_shim/sdl3inc/SDL3/SDL.h` +
`sdl3_wasm.c`), which paints the renderer into an RGBA framebuffer and feeds it
pointer/keyboard/text events; the embedded Barlow font replaces the system
font files. The wrapper `wasm/e-journal_wasm.c` renames `main()` away, reuses
the JournalApp store, editor widgets and themes,
and exports `cp_init/cp_frame/cp_pointer/cp_key/cp_text/cp_sound/cp_state`.
`web/cui.js` blits the framebuffer to a canvas and forwards mouse clicks, typed title/tags/body text and Enter for newlines; the JSON database lives in the in-memory virtual FS and web/cui.js mirrors it to localStorage so entries survive reloads.

Play in browser: https://haseeb-heaven.github.io/awesome-c-plus/?app=e-journal
(or open `web/index.html?app=e-journal` locally). Verified headlessly by
`node tests/wasm/smoke.mjs` and in real Chrome by
`node tests/wasm/cui_browser.mjs`.

## Tests

```sh
python3 -m unittest discover -s tests/e-journal -v
```

16 tests cover the internal selftest, help, PNG screenshot theme colours,
theme switching (state + pixels), search/tag filtering, entry selection,
creating + saving a multi-line entry and verifying the JSON db on disk,
title validation, revision bump on edit, duplicate + confirmed delete,
Settings export/import backup, a scripted draft screenshot, the JSON
benchmark row and the dist binary. See `tests/e-journal/README.md`.

## Benchmark

Measured on an Apple Silicon MacBook Pro (arm64, macOS) with the release
binary, headless (`SDL_VIDEO_DRIVER=dummy`, vsync off) via
`python3 benchmarks/e-journal/bench.py`:

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 276.3 ms | 2.302 ms | 434 |
| 300 | 712.8 ms | 2.376 ms | 421 |
| 600 | 1656.4 ms | 2.761 ms | 362 |

About 2.3–2.8 ms per 1020×660 frame, 318 KB release binary. The Goose
original has no comparable headless benchmark, so no external baseline is
quoted. Details in `benchmarks/e-journal/results.md`.

## Port notes

`Palette` (the four themes), `TagList` (split / dedupe / normalize),
`Entry`, `JsonOut`, `JournalStore` (JSON encode/decode, atomic save, demo
seed), `JournalButtons` and `JournalApp` (store, editors, prompts and the
`ui()` frame) are Modern C+ classes carrying the same behaviour as the Goose
originals. The Goose `ui::edit_buffer` text editor is replaced by the shared
`CuiEdit` from `apps/common/cui.hp` (wrapped multi-line drawing, caret
placement by click, undo snapshots). Persistence still uses a temp-file +
`rename()` atomic write.
