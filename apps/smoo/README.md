# smoo — a native text editor in C+

A professional, keyboard-first text editor written in **Modern C+** on **SDL3**.
One native window with tabs, a workspace file tree, syntax highlighting for
six languages, find & replace, a command palette, grouped undo/redo and a
piece-table buffer that stays fast on multi-megabyte files.

![smoo editing a C+ file with the workspace tree, three tabs and syntax highlighting](../../docs/screenshots/smoo/smoo-editor.png)

## Features

| Area | What it does |
| --- | --- |
| **Editing** | Text input with Shift/punctuation, Enter (auto-indent), Tab (4 spaces), Backspace/Delete; selection with Shift+arrows, Home/End, mouse drag and double-click; word navigation (Cmd/Alt+arrows); PageUp/PageDown; 256-level undo/redo grouped into typing bursts; word wrap (Alt+Z) |
| **Clipboard** | Cmd+C / Cmd+X / Cmd+V through the macOS clipboard (`SDL_SetClipboardText` / `SDL_GetClipboardText`) |
| **Files** | Open with Cmd+O (path prompt) or the CLI argument or the sidebar; Save (Cmd+S); Save As (Cmd+Shift+S); New (Cmd+N); recent files list in the sidebar when no folder is open; `*` modified marker in the tab, title bar and status bar; LF/CRLF detection on load, CRLF preserved on save; dirty check on tab close and quit (Save / Discard / Cancel) |
| **Workspace sidebar** | Open a folder (Cmd+Shift+O, or a folder argument); expandable/collapsible tree; click a file to open it in a tab; the active file is highlighted; Cmd+B toggles the sidebar |
| **Tabs** | Multiple documents per window; click a tab or its `x` to close; Cmd+W closes with a dirty confirm; Cmd+Shift+] / Cmd+Shift+[ cycle |
| **Find & replace** | Cmd+F / Cmd+H bar; "3 of 17" match count; Enter / Shift+Enter next/prev with wrap-around; case toggle (`Aa`); Tab switches to the replacement field; Cmd+R replaces one, Cmd+Shift+R replaces all (one undo step) |
| **Syntax highlighting** | C/C++ (including `.cp`/`.hp`), Python, JavaScript/TypeScript, JSON, Markdown, shell — keywords, types, strings, comments, numbers, preprocessor, headings; multi-line block comments/strings/fences carry state between lines; per-line state cache invalidates from the edited line so typing stays incremental |
| **Editor chrome** | Line numbers, current-line highlight, cursor blink, status bar (file, `*`, Ln/Col, lines, words, chars, encoding, EOL, language, line count, wrap state, font size), zoom with Cmd++ / Cmd+- / Cmd+0 (9–30 pt) |
| **Command palette** | Cmd+Shift+P; type to filter, Up/Down to pick, Enter to run; every command in the editor is reachable from it |
| **Large files** | Piece-table buffer: no full-document copies per keystroke; the line index is rebuilt lazily and shifted incrementally; rendering only touches visible rows; status stats are cached per document version |

## Screenshots

| | |
| --- | --- |
| ![Find bar with match count](../../docs/screenshots/smoo/smoo-find.png) | ![Find and replace bar](../../docs/screenshots/smoo/smoo-replace.png) |
| Find bar: query, `1 of 9` count, case toggle, prev/next, match highlighted | Find & replace: replacement field, Replace, All |
| ![Command palette filtered to zoom](../../docs/screenshots/smoo/smoo-palette.png) | ![Unsaved changes dialog](../../docs/screenshots/smoo/smoo-unsaved-dialog.png) |
| Command palette (Cmd+Shift+P) filtered to "zoom" | Dirty close confirm: Save / Discard / Cancel |
| ![5 MB file with find count](../../docs/screenshots/smoo/smoo-large-file.png) | |
| A 5 MB / 90k-line file: find shows `4 of 12858` | |

## Keyboard shortcuts

| Action | Shortcut |
| --- | --- |
| New file / Open path / Open folder | Cmd+N / Cmd+O / Cmd+Shift+O |
| Save / Save As | Cmd+S / Cmd+Shift+S |
| Close tab / Quit | Cmd+W / Cmd+Q |
| Next tab / Previous tab | Cmd+Shift+] / Cmd+Shift+[ |
| Toggle sidebar / Toggle word wrap | Cmd+B / Alt+Z |
| Find / Find & replace | Cmd+F / Cmd+H |
| Find next / previous | Cmd+G / Cmd+Shift+G (or Enter / Shift+Enter in the find bar) |
| Replace one / Replace all (in replace bar) | Cmd+R / Cmd+Shift+R |
| Undo / Redo | Cmd+Z / Cmd+Shift+Z |
| Copy / Cut / Paste | Cmd+C / Cmd+X / Cmd+V |
| Select all | Cmd+A |
| Select with arrows | Shift+arrows / Shift+Home / Shift+End / Shift+PageUp/Down |
| Line start / end | Home / End |
| Word left / right | Cmd+Left / Cmd+Right (or Alt+arrows) |
| Document start / end | Cmd+Up / Cmd+Down |
| Page up / down | PageUp / PageDown |
| Go to line | Cmd+L |
| Zoom in / out / reset | Cmd++ (Cmd+=) / Cmd+- / Cmd+0 |
| Command palette | Cmd+Shift+P |
| Dialog confirm / cancel | Enter / Esc (confirm dialog: Enter save, D discard, Esc cancel) |

## Build

```sh
# macOS (SDL3 + c+ in PATH). Builds the CoreText font shim, the C+ editor and
# copies the release binary to dist/smoo-macos-arm64.
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh
```

On Linux, `build.sh` compiles the same C+ sources against SDL3 without the
CoreText shim (`smoo_font.h` fallback). On Windows use `build.ps1` (MSYS2 +
SDL3 development files; the CoreText atlas is macOS-only, so the Windows
build uses SDL's built-in font).

## Run

```sh
smoo                       # empty window
smoo notes.md              # open a file (its folder becomes the workspace)
smoo myfolder notes.md     # open a folder and a file
```

Headless modes:

```sh
smoo --selftest            # 95 core checks: editing, undo, find, EOL, highlighting, tree, recents
smoo --tree <dir>          # print the workspace tree
smoo --stats <file>        # lines / words / chars
smoo --lang <file>         # detected language
smoo --classify <file>     # print per-character highlight styles (debug/CI)
smoo --grep <dir> <word>   # search a folder
smoo --bench <file> [n]    # JSON latency benchmark (open, insert, delete, find, undo, RSS)
smoo --version
```

## Tests

```sh
python3 -m pytest tests/smoo/test_smoo.py -q
```

13 tests: the headless `--selftest`, CLI modes (`--tree`, `--stats`,
`--lang`, `--classify` exact style strings for C and Python, block-comment
state carry, `--grep`, `--bench` JSON), the release binary's selftest and
a macOS GUI launch test that asserts the window title.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (M2, arm64, macOS 27) with
`python3 benchmarks/smoo/bench.py`:

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Open (load + piece table) | 0.6 ms | 8.9 ms |
| Insert per keystroke | 0.1 µs | 0.31 µs |
| Delete per keystroke | 0.8 µs | 1.1 µs |
| Find (count all matches + first hit) | 3.8 ms | 28.1 ms |
| Undo 200 edits | 0.04 ms | 0.04 ms |
| Resident memory (RSS) | 10.6 MB | 22.9 MB |

Release binary 204 KiB; headless selftest 12.6 ms; GUI launch to first
window on the 5 MB file 1.21 s. Full numbers and notes in
[benchmarks/smoo/results.md](../../benchmarks/smoo/results.md).

## How it works

```
apps/smoo/src/
  smoo_core.h    public core API (documents, editing, find, highlighting, tree, recents)
  smoo_core.cp   headless core + selftest + benchmark + CLI entry
  smoo_ui.cp     SDL3 window: tabs, sidebar, find bar, palette, dialogs, editor view
  smoo_font.h/.m CoreText glyph atlas (macOS): 95 ASCII glyphs of the system monospaced font
  build.sh/ps1
```

* **Piece table** (`smoo_core.cp`) — a document is an ordered list of
  `(start, len, src)` pieces into the immutable original bytes or an
  append-only add buffer (64 KiB chunks). Inserting appends to the add
  buffer and inserts one piece; deleting splits pieces and drops the range;
  neighbours are coalesced. A 5 MB document is one piece until the first
  edit.
* **Undo / redo** — each edit (or typing burst, via `smoo_undo_begin` /
  `smoo_undo_end`) pushes a snapshot of the piece list, add-buffer length
  and document length into a paged arena; 256 levels deep; redo is a
  second stack cleared on the next edit.
* **Line index** — a `line_starts` array maintained by binary search on
  edits: single-line edits just shift suffix offsets, newline edits
  invalidate and rebuild lazily in one linear pass over the pieces.
* **Find / replace** — a document copy is folded to lowercase once per
  query, then scanned with `memchr` + `memcmp` (wrap-around, backward,
  case toggle, overlapping-safe counting). Replace-all collects the hits
  first, applies them back-to-front inside one undo group.
* **Highlighting** — `smoo_hl_line(lang, line, len, state_in, styles,
  &state_out)` classifies one line and returns the carry state (block
  comment, triple-quoted string, template literal, fenced code). The UI
  keeps a per-line state array; an edit invalidates from the edited line
  and states are recomputed lazily only up to the visible rows.
* **Rendering** — `smoo_font.m` rasterises an ASCII glyph atlas of
  SF Mono (regular + semibold) with CoreText at the current zoom, uploaded
  once as an SDL texture; the editor tints glyphs per syntax colour. Every
  other pixel (tab bar, sidebar, find bar, palette, dialogs, status bar) is
  drawn with SDL primitives.
* **Layout** — editing surface coordinates are device pixels (HiDPI aware);
  SDL pointer coordinates are scaled by the backing scale. Word wrap breaks
  rows at `wrap_cols` display columns (tabs = 4), so scrolling, hit
  testing, vertical motion and selection all work in visual rows.

## Limitations

* UTF-8 text is stored and drawn byte-wise: navigation moves by byte and
  the glyph atlas covers ASCII 32–126 (other bytes render as `?`).
* One window per process, up to 16 tabs; workspace is a flat expanded-file
  view (no rename/delete in the sidebar).
* Open/Save As use an in-app path prompt rather than a native file chooser.
