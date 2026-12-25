# smoo — minimal native text editor

A tiny native macOS text editor written in C+: a **piece-table text buffer backed by a paged arena**, an AppKit window with a native `NSTextView`, open/save, undo/redo and a live status bar.

![smoo editing a sample file](../../docs/screenshots/smoo/smoo-editor.png)

## Why C+?

The buffer core is plain C inside `.cp` sources compiled with the C+ compiler driver (`c+ build --release`). C+ gives us a single toolchain for the portable core and a release binary that links against a small Objective-C AppKit shim. The alpha 0.3.3 ownership analyzer produces false positives on the manual arena/owner code, so the build passes `--legacy-c` to the driver (the same `.cp` source compiles as plain C) and keeps the safety-critical logic in bounds-checked arena helpers.

## How it works

* **Paged arena** — every allocation comes from 4 KiB pages linked in a list (`SmooArena`). Nothing is freed individually; the document owns the arena.
* **Piece table** — a document is a list of `(start, len, source)` pieces pointing into two immutable buffers: the original file bytes (in the arena) and an append-only add buffer (64 KiB chunks in the arena). Inserts just append to the add buffer and insert a piece; deletes split pieces. Adjacent contiguous pieces are coalesced.
* **Undo/redo** — snapshots of the piece list + add-buffer length (up to 64 deep), stored in the arena.
* **Native window** — `src/text_editor.m` is a small AppKit shim (window, menu bar, `NSTextView`, status bar, Open/Save panels). The C+ side exposes `smoo_stats_bytes` for the status bar and owns the file format.

## Build

```sh
# macOS (clang + c+ in PATH)
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh            # -> bin/smoo, dist/smoo/smoo-macos-arm64

# Linux: headless build (selftest/version); AppKit window is macOS-only
./build.sh
```

Windows: `build.ps1` documents why the GUI is unsupported (AppKit shim is macOS only) and shows the headless C+ core command.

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

The GUI test launches the binary on a copy of `samples/welcome.txt` and asserts the AppKit window title through System Events.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27, arm64), `benchmarks/smoo/bench.py`:

| Metric | Value |
| --- | --- |
| Release binary size | 95,032 bytes |
| `--selftest` median (11 checks, 150 KB spill, save/load) | 5.38 ms |
| GUI cold start to window title | 239 ms |
| Idle RSS | 107 MB (AppKit baseline) |
| Idle CPU | 0.0 % |

See [benchmarks/smoo/results.md](../../benchmarks/smoo/results.md).

## Screenshots

![smoo editor window](../../docs/screenshots/smoo/smoo-editor.png)
