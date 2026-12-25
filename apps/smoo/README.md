# smoo — minimal native text editor

A tiny native macOS text editor written in C+: a **piece-table text buffer backed by a paged arena**, a Modern C+ SDL3 window (`stdlib/gfx_sdl3.hp` + `stdlib/input.hp`), open/save, undo/redo and a live status bar.

![smoo editing a sample file](../../docs/screenshots/smoo/smoo-editor.png)

## Why C+?

The piece-table core lives in `src/smoo_core.cp` with its API declared in `src/smoo_core.h`. It compiles in C+'s default checked mode (`c+ build --release`): the paged arena, undo/redo snapshots and the byte buffer are checked by the C+ analyzer, and the window/UI layer is built entirely in C+ on SDL3 through the C+ stdlib facade.

## How it works

* **Paged arena** — every allocation comes from 4 KiB pages linked in a list (`SmooArena`). Nothing is freed individually; the document owns the arena.
* **Piece table** — a document is a list of `(start, len, source)` pieces pointing into two immutable buffers: the original file bytes (in the arena) and an append-only add buffer (64 KiB chunks in the arena). Inserts just append to the add buffer and insert a piece; deletes split pieces. Adjacent contiguous pieces are coalesced.
* **Undo/redo** — snapshots of the piece list + add-buffer length (up to 64 deep), stored in the arena.
* **Window/UI** — `smoo_run_gui` in `src/smoo_core.cp` uses the C+ stdlib SDL3 facade (`stdlib/gfx_sdl3.hp`, `stdlib/input.hp`) for the window, text input, undo/redo shortcuts and status bar; `smoo_stats_bytes` feeds the status bar.

## Workspace and find (Yunshiro/smoo parity)

The original **Smoo** is an Electron Markdown editor built around a workspace
folder, a file tree, find/replace and autosave. Those behaviours are here:

* **Workspace tree** — `smoo <folder>` (or a file inside it) opens a sidebar
  listing the folder's `.md` / `.mdx` / `.markdown` / `.txt` files
  (`--tree <dir>` prints the same list headlessly). Click a file to open it;
  `Cmd+B` toggles the tree. The first file opens automatically.
* **Find & replace** — `Cmd+F` opens the find bar, `Cmd+H` find+replace;
  type the query, `Tab` switches to the replacement field, `Enter` /
  `Shift+Enter` jump to the next / previous match, `Cmd+R` replaces the
  current match, `Esc` closes. Matching is case-insensitive.
* **Autosave** — 700 ms after the last edit the file is written back to disk
  (the title bar shows `*` while dirty).
* **Full-text search** — `smoo --grep <dir> <word>` prints `file:line: text`
  for every match in the workspace.
* **Status bar** — `Tile *  Ln 12, Col 4  lines · words · chars`.
* **Words/char stats** — `smoo --stats <file>`.

```sh
smoo ~/notes                          # workspace + file tree
smoo --tree apps/smoo/samples
smoo --grep apps/smoo/samples smoo
smoo --stats apps/smoo/samples/welcome.txt
```

## Build

```sh
# macOS (SDL3 + c+ in PATH)
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh            # -> bin/smoo, dist/smoo-macos-arm64

# Linux: SDL3 build (install libsdl3-dev / SDL3)
./build.sh
```

Windows: `build.ps1` shows the headless C+ core command; the SDL3 window links with the SDL3 development files.

## Usage

```sh
smoo [file]          # open the native editor, optionally loading a file
smoo --selftest      # headless piece-table buffer tests (insert, delete, undo, spill, save)
smoo --version
```

In the editor: `Cmd+O` open, `Cmd+S` save, `Cmd+Shift+S` save as, `Cmd+Z` / `Cmd+Shift+Z` undo/redo. The status bar shows file, line/column, line count, word count and character count.

## Tests

```sh
python3 -m pytest tests/smoo/test_smoo.py -q    # 5 tests
```

The GUI test launches the binary on a copy of `samples/welcome.txt` and asserts the SDL3 window title through System Events.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27, arm64), `benchmarks/smoo/bench.py`:

| Metric | Value |
| --- | --- |
| Release binary size | 95,032 bytes |
| `--selftest` median (11 checks, 150 KB spill, save/load) | 5.38 ms |
| GUI cold start to window title | 239 ms |
| Idle RSS | SDL3 window layer (see benchmark run) |
| Idle CPU | 0.0 % |

See [benchmarks/smoo/results.md](../../benchmarks/smoo/results.md).

## Screenshots

![smoo editor window](../../docs/screenshots/smoo/smoo-editor.png)
