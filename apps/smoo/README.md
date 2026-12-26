# smoo — a native text editor in C+

A professional, keyboard-first text editor written in **Modern C+** on **SDL3**.
One native window with tabs, a workspace file tree, syntax highlighting for
six languages, literal and regex find & replace, line operations, a command
palette covering every command, themes, a preferences screen, grouped
undo/redo and a piece-table buffer that stays fast on multi-megabyte files.

![smoo editing a C+ file with the workspace tree, three tabs and syntax highlighting](../../docs/screenshots/smoo/smoo-editor.png)

## Features

| Area | What it does |
| --- | --- |
| **Editing** | Text input with Shift/punctuation, Enter (auto-indent), Tab (indent selection / insert configured spaces), Backspace/Delete; selection with Shift+arrows, Home/End, mouse drag and double-click; smart Home; word navigation (Option+arrows); line navigation (Cmd+Left/Right); PageUp/PageDown; 256-level undo/redo grouped into typing bursts; word wrap (Alt+Z); tab width 2/4/8 |
| **Clipboard** | Cmd+C / Cmd+X / Cmd+V through the macOS clipboard (`SDL_SetClipboardText` / `SDL_GetClipboardText`) |
| **Files** | Native macOS open / open-folder / save-as panels (`NSOpenPanel` / `NSSavePanel`); in-app path prompt as fallback (and via the palette "Open File Path…" / "Save As Path…" commands); CLI file/folder arguments; sidebar; Save (Cmd+S); Save As (Cmd+Shift+S); New (Cmd+N); recent files list in the sidebar when no folder is open; `*` modified marker in the tab, title bar and status bar; LF/CRLF detection on load, CRLF preserved on save; dirty check on tab close and quit (Save / Discard / Cancel) |
| **Crash-safe save** | Writes to a temp file in the target directory, fsyncs it, renames it over the target and fsyncs the directory; copies the previous contents to `<file>~` before replacing; preserves the file mode. Reports concrete errors (permission denied, read-only, no such directory, is a directory, no space) in the status bar instead of silently failing; read-only files show `RO` in the status bar |
| **Workspace sidebar** | Open a folder (Cmd+Shift+O, native panel or folder argument); expandable/collapsible tree; click a file to open it in a tab; the active file is highlighted; Cmd+B toggles the sidebar |
| **Tabs** | Multiple documents per window (up to 16); click a tab or its `x` to close; Cmd+W closes with a dirty confirm; Cmd+Shift+] / Cmd+Shift+[ cycle; drag a tab to reorder it, or use Cmd+Shift+Alt+] / Cmd+Shift+Alt+[ |
| **Find & replace** | Cmd+F / Cmd+H bar; literal or regex mode (`Aa` case toggle, `.*` regex toggle); "3 of 17" match count; regex errors shown as `bad regex`; Enter / Shift+Enter next/prev with wrap-around; Tab switches to the replacement field; Cmd+R replaces one, Cmd+Shift+R replaces all (one undo step); regex supports `.` `*` `+` `?` `^` `$` `[classes]` `[^...]` `\d \w \s \D \W \S` `(...)` groups and `|` alternation; replacements expand `$1`–`$9` / `\1`–`\9`, `$&`/`$0` and `\n` `\t` |
| **Line operations** | Duplicate line(s) (Cmd+Shift+D), move line(s) up/down (Option+Up/Down), toggle line comment (Cmd+/, `//` for C-family/JS/JSON, `#` for Python/shell/Markdown), indent (Cmd+]) / outdent (Cmd+[), delete line (Cmd+Shift+K), trim trailing whitespace; all observable from the palette and tested headlessly |
| **Syntax highlighting** | C/C++ (including `.cp`/`.hp`), Python, JavaScript/TypeScript, JSON, Markdown, shell — keywords, types, strings, comments, numbers, preprocessor, headings; multi-line block comments/strings/fences carry state between lines; per-line state cache invalidates from the edited line; plain text and JSON skip the state cache |
| **Editor chrome** | Line numbers, current-line highlight, cursor blink, status bar (file, `*`, `RO`, Ln/Col, lines, words, chars, encoding, EOL, language, line count, wrap state, font size, theme), zoom with Cmd++ / Cmd+- / Cmd+0 (9–30 pt) |
| **Command palette** | Cmd+Shift+P; type to filter, Up/Down to pick, Enter to run; scrolls through all matches; every command in the editor (files, tabs, line operations, find, view, format, help/preferences, quit) is reachable from it |
| **Themes & preferences** | Three built-in themes — dark, light, high-contrast — plus a preferences screen (Cmd+,) for theme, font size, tab width, word wrap, sidebar and session restore; changes apply live and persist |
| **Settings & session** | `~/.config/smoo/settings.conf` (override the directory with `SMOO_HOME`): theme, font size, tab width, wrap, sidebar, restore-session, regex mode, active tab, workspace and up to 16 open files; restores the session on the next launch when no file/folder argument is given; recent files persist in `recent.txt` |
| **Large files** | Piece-table buffer: no full-document copies per keystroke; incremental line index and incremental line/word/char stats; cached document/lowercase search buffer; rendering only touches visible rows; plain-text fast path skips highlighting state; caret movement is a binary search over the line index |

## Screenshots

| | |
| --- | --- |
| ![Find bar with match count](../../docs/screenshots/smoo/smoo-find.png) | ![Find and replace bar](../../docs/screenshots/smoo/smoo-replace.png) |
| Find bar: query, `n of m` count, case toggle, prev/next, match highlighted | Find & replace: replacement field, Replace, All |
| ![Regex find and replace](../../docs/screenshots/smoo/smoo-regex.png) | ![Command palette filtered to line commands](../../docs/screenshots/smoo/smoo-palette.png) |
| Regex mode (`.*` enabled): `[0-9]+` with "1 of 8" matches | Command palette (Cmd+Shift+P) filtered to line operations |
| ![Preferences screen](../../docs/screenshots/smoo/smoo-prefs.png) | ![Unsaved changes dialog](../../docs/screenshots/smoo/smoo-unsaved-dialog.png) |
| Preferences screen (Cmd+,): theme, font size, tab width, wrap, sidebar, session restore | Dirty close confirm: Save / Discard / Cancel |
| ![Light theme](../../docs/screenshots/smoo/smoo-light.png) | ![5 MB file in smoo](../../docs/screenshots/smoo/smoo-large-file.png) |
| Light theme | A 5 MB / 87k-line file open in the editor |

All screenshots are rendered by the real UI through `smoo --screenshot <out.png> <scene> [files...]` (scenes: `editor`, `find`, `replace`, `regex`, `palette`, `palette-all`, `prefs`, `confirm`, `light`, `contrast`, `large`), so they stay reproducible.

## Keyboard shortcuts

| Action | Shortcut |
| --- | --- |
| New file / Open file / Open file path prompt | Cmd+N / Cmd+O / (palette "Open File Path…") |
| Open folder | Cmd+Shift+O |
| Save / Save As | Cmd+S / Cmd+Shift+S |
| Close tab / Quit | Cmd+W / Cmd+Q |
| Next tab / Previous tab | Cmd+Shift+] / Cmd+Shift+[ |
| Move tab left / right | Cmd+Shift+Alt+[ / Cmd+Shift+Alt+] (or drag) |
| Toggle sidebar / Toggle word wrap | Cmd+B / Alt+Z |
| Find / Find & replace | Cmd+F / Cmd+H (also Cmd+Option+F) |
| Find next / previous | Cmd+G / Cmd+Shift+G (or Enter / Shift+Enter in the find bar) |
| Toggle regex search | `.*` button in the find bar, or palette "Toggle Regex Search" |
| Replace one / Replace all (in replace bar) | Cmd+R / Cmd+Shift+R |
| Undo / Redo | Cmd+Z / Cmd+Shift+Z |
| Copy / Cut / Paste | Cmd+C / Cmd+X / Cmd+V |
| Select all | Cmd+A |
| Line start / end | Cmd+Left / Cmd+Right (Home / End: smart home / end) |
| Word left / right | Option+Left / Option+Right |
| Document start / end | Cmd+Up / Cmd+Down |
| Delete to line start / delete word backward | Cmd+Backspace / Option+Backspace |
| Delete word forward | Option+Delete |
| Indent / Outdent selection or line | Tab / Shift+Tab, or Cmd+] / Cmd+[ |
| Toggle line comment | Cmd+/ |
| Duplicate line | Cmd+Shift+D (or Option+Shift+Down) |
| Move line up / down | Option+Up / Option+Down |
| Delete line | Cmd+Shift+K |
| Select with arrows / words / to line or document ends | Shift+arrows / Option+Shift+Left/Right / Cmd+Shift+Left/Right/Up/Down |
| Go to line | Cmd+L |
| Zoom in / out / reset | Cmd++ (Cmd+=) / Cmd+- / Cmd+0 |
| Preferences / Command palette | Cmd+, / Cmd+Shift+P |
| Dialog confirm / cancel | Enter / Esc (dirty confirm: Enter save, D discard, Esc cancel) |

## Build

```sh
# macOS (SDL3 + c+ in PATH; links the system zlib for PNG screenshots).
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
cd apps/smoo
./build.sh        # -> bin/smoo and dist/smoo-macos-arm64
```

On macOS, `build.sh` compiles the CoreText glyph-atlas + native-panel shim
(`src/smoo_font.m`), builds the C+ editor against SDL3 and copies the release
binary to `dist/smoo-macos-arm64`. On Linux it compiles the same C+ sources
against SDL3 + zlib without CoreText/native panels (the UI falls back to
SDL's built-in debug font and the in-app path prompt). `build.ps1` documents
the Windows build command (MSYS2 + SDL3 + zlib; CoreText/native panels are
macOS-only; not exercised in CI here).

## Run

```sh
smoo                       # existing session or empty window
smoo notes.md              # open a file (its folder becomes the workspace)
smoo myfolder notes.md     # open a folder and a file
```

Headless modes:

```sh
smoo --selftest              # 146 core checks (editing, undo, find, regex, line ops, EOL, stats, save, settings, highlighting, tree, recents)
smoo --tree <dir>            # print the workspace tree
smoo --stats <file>          # lines / words / chars
smoo --lang <file>           # detected language
smoo --classify <file>       # per-character highlight styles (debug/CI)
smoo --grep <dir> <word>     # search a folder
smoo --bench <file> [n]      # JSON buffer latency benchmark
smoo --bench-ui <file> [n]   # JSON per-frame UI simulation benchmark
smoo --save <file>           # read stdin, save atomically with a <file>~ backup
smoo --regex <file> <pattern> [--icase]         # print matches (pos len line text)
smoo --regex-replace <file> <pattern> <repl> [--icase]
smoo --lineop <file> <op> <line> [endline]      # duplicate|up|down|comment|indent|outdent|delete|trim
smoo --settings              # print persisted settings
smoo --set <key> <value>     # change a persisted setting (theme, font_pt, wrap, sidebar, restore_session, tab_width, find_regex, workspace, session)
smoo --screenshot <out.png> <scene> [files...]  # render a scene to PNG
smoo --version
```

## Compatibility matrix

| Platform | Build | Font rendering | Open/Save dialogs | Release asset |
| --- | --- | --- | --- | --- |
| macOS arm64 | `build.sh` (CoreText + SDL3 + zlib) | CoreText glyph atlas | Native `NSOpenPanel` / `NSSavePanel` | `dist/smoo-macos-arm64` |
| Linux x86_64 | `build.sh` (SDL3 + zlib, no shim) | SDL built-in debug font fallback | In-app path prompt | Build from source (not yet attached to releases) |
| Windows | `build.ps1` documents the command | SDL built-in debug font fallback | In-app path prompt | Not built/tested here |

Feature matrix:

| Capability | Status | Notes |
| --- | --- | --- |
| Editing, selection, clipboard, undo/redo | Done | 256-level grouped undo |
| Tabs + drag reorder | Done | up to 16 tabs |
| Workspace tree + recents | Done | flat expanded tree, no rename/delete |
| Literal + regex find & replace | Done | subset of regex syntax; groups in replacements |
| Line operations | Done | duplicate, move, comment, indent, outdent, delete, trim |
| Command palette | Done | covers every command, scrolls |
| Themes + preferences | Done | dark, light, high-contrast |
| Settings + session restore | Done | `~/.config/smoo/settings.conf`; file list + active tab, not cursor positions |
| Atomic save + backup + error reporting | Done | temp file + fsync + rename; `<file>~` backup |
| Native macOS open/save panels | Done | path prompt remains as fallback |
| Large-file responsiveness | Done | measured per-frame UI work ~2 ms on 5 MB; see benchmarks |
| Syntax highlighting | Done | six languages |
| LSP / completion / multi-cursor / code folding | Not included | outside this editor's scope |

## Tests

```sh
python3 -m pytest tests/smoo/test_smoo.py -q
```

30 tests (plus one macOS GUI window-title test that is skipped when the
screen is locked). Coverage: the headless `--selftest` (146 checks) on both
the working binary and `dist/smoo-macos-arm64`; CLI modes; regex search and
group replacement; line operations; atomic save, backups, CRLF round-trip and
unwritable/missing-directory errors; settings/session persistence; 5 MB
performance budgets for both the buffer and simulated UI frames; and
rendered screenshots for every UI scene (the screenshot tests run the real
window through the SDL software renderer, so they don't depend on an unlocked
display).

## Benchmarks

Measured on this Apple Silicon MacBook Pro (M2, arm64, macOS 27) with
`python3 benchmarks/smoo/bench.py` (best of 3–5 rounds; full numbers and
method in [benchmarks/smoo/results.md](../../benchmarks/smoo/results.md)):

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Open (load + piece table) | 0.60 ms | 5.67 ms |
| Insert per keystroke | 0.11 µs | 0.14 µs |
| Delete per keystroke | 0.80 µs | 0.37 µs |
| Find (count all + first hit) | 692 µs | 6.98 ms |
| Count matches (cached buffer) | 1.34 ms | 14.14 ms |
| Undo 256 edits | 0.03 ms | 0.04 ms |
| Visible rows + highlight per frame (UI simulation) | 1.55 ms | 1.59 ms |
| Caret move through line index (UI simulation) | 0.22 µs | 0.21 µs |
| Resident memory (RSS) | 10.0 MB | 27.1 MB |

Release binary 273 KiB; headless selftest 11.9 ms (146 checks); a 5 MB file
opened, rendered and written to PNG in 455.0 ms. Baseline comparison: Python
counts case-insensitive matches in the same 5 MB file in 0.00570 s vs smoo
0.01382 s, so **C+ slower 2.4x** on that scan (honest; CPython's lowercase +
`find` loops are vectorised C).

## How it works

```
apps/smoo/src/
  smoo_core.h    public core API (documents, editing, find/regex, line ops, settings, highlighting, tree, recents)
  smoo_core.cp   headless core + selftest + benchmarks + PNG writer + CLI entry
  smoo_ui.cp     SDL3 window: themes, tabs, sidebar, find bar, palette, preferences, dialogs, editor view
  smoo_font.h/.m CoreText glyph atlas + native open/save panels (macOS)
  build.sh/ps1
```

* **Piece table** (`smoo_core.cp`) — a document is an ordered list of
  `(start, len, src)` pieces into the immutable original bytes or an
  append-only add buffer (64 KiB chunks). Inserting appends to the add
  buffer and inserts one piece; deleting splits pieces and drops the range;
  neighbours are coalesced. A 5 MB document is one piece until the first edit.
* **Undo / redo** — each edit (or typing burst, via `smoo_undo_begin` /
  `smoo_undo_end`) pushes a snapshot of the piece list, add-buffer length and
  document length into a paged arena; 256 levels deep; redo is a second stack
  cleared on the next edit.
* **Line index & stats** — `line_starts` is maintained incrementally for
  single-line edits and rebuilt lazily after newline edits; line/word/char
  stats are updated incrementally from the edited range so the status bar
  never rescans a large file on keystrokes.
* **Find / replace & regex** — literal search folds a cached document copy
  once per version and scans with `memchr` + `memcmp`. The regex engine is a
  compact Thompson-style compiler + backtracking VM supporting classes,
  anchors, groups, alternation and `* + ?`, with step limits against
  catastrophic backtracking; replace-all applies matches back-to-front as
  one undo step.
* **Line operations** — `smoo_line_op` implements duplicate, move, comment
  toggle, indent/outdent, delete and trim on a line selection; the UI maps
  language to comment prefix.
* **Atomic save** — temp file → fsync → rename → fsync directory, with a
  `<file>~` backup and errno-mapped error messages.
* **Highlighting** — `smoo_hl_line(lang, line, len, state_in, styles,
  &state_out)` classifies one line and returns the carry state (block
  comment, triple-quoted string, template literal, fenced code). The UI
  keeps a per-line state array invalidated from the edited line.
* **Rendering** — `smoo_font.m` rasterises an ASCII glyph atlas of SF Mono
  (regular + semibold) with CoreText at the current zoom, uploaded once as
  an SDL texture; the editor tints glyphs per syntax colour. Every other
  pixel is drawn with SDL primitives, coloured from the active theme.
* **Screenshots** — `--screenshot` forces the SDL software renderer, renders
  a scene, reads the back-buffer and writes a PNG (zlib) for the docs/tests.

## Honest gaps

* UTF-8 text is stored and drawn byte-wise: navigation moves by byte and the
  glyph atlas covers ASCII 32–126 (other bytes render as `?`).
* One window per process, up to 16 tabs; the workspace is a flat expanded-file
  view (no rename/delete/new-file in the sidebar) and does not watch the disk
  for external changes.
* Native open/save panels and the CoreText atlas are macOS-only; Linux/Windows
  build uses the in-app path prompt and SDL's debug font. The Linux release
  binary is not yet built in this repo's release pipeline; `build.ps1` is
  documented but not built here.
* Session restore reopens files and the active tab; it does not restore
  cursor positions or unsaved buffers. Crash recovery relies on the atomic
  save + `<file>~` backup rather than an autosave journal.
* The regex engine is a practical subset: no `{m,n}` quantifiers, no
  lookaround, no backreferences inside patterns (backreferences to captured
  groups are expanded in replacements), and a step limit aborts pathological
  patterns.
* Find is linear over a cached document copy (~8–17 ms on 5 MB), not an
  incremental index; with word wrap off, long lines are clipped rather than
  horizontally scrolled.
* No LSP/completion, multi-cursor, code folding, printing, or syntax themes
  beyond the six built-in languages.
