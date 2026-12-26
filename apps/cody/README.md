# Cody — a code editor in Modern C+

Cody is a keyboard-first **code editor** written in **Modern C+** on **SDL3**,
and the same C+ editor core also runs in the browser as WebAssembly.
One native window with tabs, a workspace file tree, syntax highlighting for
six languages, literal and regex find & replace, line operations, indent
detection, bracket matching, a command palette covering every command, themes,
a preferences screen, grouped undo/redo and a piece-table buffer that stays
fast on multi-megabyte files.

![cody editing a C+ file with the workspace tree, three tabs and syntax highlighting](../../docs/screenshots/cody/cody-editor.png)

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
| **Code editing** | Indent detection on load (tabs vs spaces and the 2/3/4/8 space width, shown in the status bar; Tab and Enter auto-indent follow the detected style); bracket matching (the pair around the cursor is highlighted, `( ) [ ] { }`, with a nesting scan); language detection from the extension plus a shebang sniff for extensionless scripts (`#!/usr/bin/env python3`); line numbers, current-line highlight and a status bar with Ln/Col, lines, words, chars, encoding, EOL, language, indent style, wrap, font size and theme |
| **Syntax highlighting** | C/C++ (including `.cp`/`.hp`), Python, JavaScript/TypeScript, JSON, Markdown, shell — keywords, types, strings, comments, numbers, preprocessor, headings; multi-line block comments/strings/fences carry state between lines; per-line state cache invalidates from the edited line; plain text and JSON skip the state cache |
| **Editor chrome** | Line numbers, current-line highlight, cursor blink, status bar (file, `*`, `RO`, Ln/Col, lines, words, chars, encoding, EOL, language, line count, wrap state, font size, theme), zoom with Cmd++ / Cmd+- / Cmd+0 (9–30 pt) |
| **Command palette** | Cmd+Shift+P; type to filter, Up/Down to pick, Enter to run; scrolls through all matches; every command in the editor (files, tabs, line operations, find, view, format, help/preferences, quit) is reachable from it |
| **Themes & preferences** | Three built-in themes — dark, light, high-contrast — plus a preferences screen (Cmd+,) for theme, font size, tab width, word wrap, sidebar and session restore; changes apply live and persist |
| **Settings & session** | `~/.config/cody/settings.conf` (override the directory with `CODY_HOME`): theme, font size, tab width, wrap, sidebar, restore-session, regex mode, active tab, workspace and up to 16 open files; restores the session on the next launch when no file/folder argument is given; recent files persist in `recent.txt` |
| **Large files** | Piece-table buffer: no full-document copies per keystroke; incremental line index and incremental line/word/char stats; cached document/lowercase search buffer; rendering only touches visible rows; plain-text fast path skips highlighting state; caret movement is a binary search over the line index |

## Try it in the browser

![Cody running as WebAssembly in the showcase player](../../docs/screenshots/cody/cody-browser.png)

`web/build-wasm.sh cody` compiles the same editor core (`cody_engine.hp` with
`CODY_WASM`: piece-table buffer, undo/redo, find & replace with regex, the
line classifier, line operations, indent detection and bracket matching) for
wasm32 with the repo's freestanding libc — no emscripten, no WASI. The page
(`web/cody.js`) paints the rows the core renders (`cp_render`) and sends
typing, editing and find back in (`cp_insert`, `cp_find`, `cp_count`,
`cp_replace`, `cp_lineop`, `cp_undo`). Open `web/index.html?app=cody`, or the
Play button on the Cody card in the showcase gallery.

Driven in headless Chrome by `tests/wasm/cody_browser.mjs`: typing changes the
buffer and the canvas, the find bar counts and selects matches, the regex
toggle searches `[0-9]+`, Comment adds `// `, Cmd+Z undoes it, the sample tabs
are separate documents, and indent/bracket detection come from the same core.

## Screenshots

| | |
| --- | --- |
| ![Find bar with match count](../../docs/screenshots/cody/cody-find.png) | ![Find and replace bar](../../docs/screenshots/cody/cody-replace.png) |
| Find bar: query, `n of m` count, case toggle, prev/next, match highlighted | Find & replace: replacement field, Replace, All |
| ![Regex find and replace](../../docs/screenshots/cody/cody-regex.png) | ![Command palette filtered to line commands](../../docs/screenshots/cody/cody-palette.png) |
| Regex mode (`.*` enabled): `[0-9]+` with "1 of 8" matches | Command palette (Cmd+Shift+P) filtered to line operations |
| ![Preferences screen](../../docs/screenshots/cody/cody-prefs.png) | ![Unsaved changes dialog](../../docs/screenshots/cody/cody-unsaved-dialog.png) |
| Preferences screen (Cmd+,): theme, font size, tab width, wrap, sidebar, session restore | Dirty close confirm: Save / Discard / Cancel |
| ![Light theme](../../docs/screenshots/cody/cody-light.png) | ![5 MB file in cody](../../docs/screenshots/cody/cody-large-file.png) |
| Light theme | A 5 MB / 87k-line file open in the editor |

All screenshots are rendered by the real UI through `cody --screenshot <out.png> <scene> [files...]` (scenes: `editor`, `find`, `replace`, `regex`, `palette`, `palette-all`, `prefs`, `confirm`, `light`, `contrast`, `large`), so they stay reproducible.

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
# macOS (SDL3 + c+ 0.4.0-alpha; build.sh finds ~/.capy/work/cplus-sdk-0.4.0
# or any c+ on PATH; links the system zlib for PNG screenshots).
cd apps/cody
./build.sh        # -> bin/cody and dist/cody-macos-arm64
```

Browser build (the same editor core compiled to WebAssembly):

```sh
web/build-wasm.sh cody      # -> web/wasm/cody.wasm (from apps/cody/wasm/)
python3 -m http.server 8000 # then open http://localhost:8000/web/index.html?app=cody
```

On macOS, `build.sh` compiles the CoreText glyph-atlas + native-panel shim
(`src/cody_font.m`), builds the C+ editor against SDL3 and copies the release
binary to `dist/cody-macos-arm64`. On Linux it compiles the same C+ sources
against SDL3 + zlib without CoreText/native panels (the UI falls back to
SDL's built-in debug font and the in-app path prompt). `build.ps1` documents
the Windows build command (MSYS2 + SDL3 + zlib; CoreText/native panels are
macOS-only; not exercised in CI here).

## Run

```sh
cody                       # existing session or empty window
cody notes.md              # open a file (its folder becomes the workspace)
cody myfolder notes.md     # open a folder and a file
```

Headless modes:

```sh
cody --selftest              # 146 core checks (editing, undo, find, regex, line ops, EOL, stats, save, settings, highlighting, tree, recents)
cody --tree <dir>            # print the workspace tree
cody --stats <file>          # lines / words / chars
cody --lang <file>           # detected language
cody --indent <file>         # detected indent style (tabs/spaces + width) and language
cody --match <file> <pos>    # matching bracket pair around a byte offset
cody --classify <file>       # per-character highlight styles (debug/CI)
cody --grep <dir> <word>     # search a folder
cody --bench <file> [n]      # JSON buffer latency benchmark
cody --bench-ui <file> [n]   # JSON per-frame UI simulation benchmark
cody --save <file>           # read stdin, save atomically with a <file>~ backup
cody --regex <file> <pattern> [--icase]         # print matches (pos len line text)
cody --regex-replace <file> <pattern> <repl> [--icase]
cody --lineop <file> <op> <line> [endline]      # duplicate|up|down|comment|indent|outdent|delete|trim
cody --settings              # print persisted settings
cody --set <key> <value>     # change a persisted setting (theme, font_pt, wrap, sidebar, restore_session, tab_width, find_regex, workspace, session)
cody --screenshot <out.png> <scene> [files...]  # render a scene to PNG
cody --version
```

## Compatibility matrix

| Platform | Build | Font rendering | Open/Save dialogs | Release asset |
| --- | --- | --- | --- | --- |
| macOS arm64 | `build.sh` (CoreText + SDL3 + zlib) | CoreText glyph atlas | Native `NSOpenPanel` / `NSSavePanel` | `dist/cody-macos-arm64` |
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
| Settings + session restore | Done | `~/.config/cody/settings.conf`; file list + active tab, not cursor positions |
| Atomic save + backup + error reporting | Done | temp file + fsync + rename; `<file>~` backup |
| Native macOS open/save panels | Done | path prompt remains as fallback |
| Large-file responsiveness | Done | measured per-frame UI work ~2 ms on 5 MB; see benchmarks |
| Syntax highlighting | Done | six languages |
| Indent detection + bracket matching | Done | shown in the status bar and highlighted in the editor; `--indent` / `--match` headless |
| Browser (WebAssembly) build | Done | `web/build-wasm.sh cody`; `web/index.html?app=cody`; same core |
| LSP / completion / multi-cursor / code folding | Not included | outside this editor's scope |

## Tests

```sh
python3 -m pytest tests/cody/test_cody.py -q
```

33 tests (plus one macOS GUI window-title test that is skipped when the
screen is locked). Coverage: the headless `--selftest` (162 checks) on both
the working binary and `dist/cody-macos-arm64`; CLI modes; regex search and
group replacement; line operations; atomic save, backups, CRLF round-trip and
unwritable/missing-directory errors; settings/session persistence; 5 MB
performance budgets for both the buffer and simulated UI frames; and
rendered screenshots for every UI scene (the screenshot tests run the real
window through the SDL software renderer, so they don't depend on an unlocked
display). The WebAssembly side is covered by `tests/wasm/smoke.mjs` (Node) and
`tests/wasm/cody_browser.mjs` (headless Chrome over CDP: typing, find, regex,
line comment, undo, tabs, indent and bracket exports).

## Benchmarks

Measured on this Apple Silicon MacBook Pro (M2, arm64, macOS 27) with
`python3 benchmarks/cody/bench.py` (best of 3–5 rounds; full numbers and
method in [benchmarks/cody/results.md](../../benchmarks/cody/results.md)):

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Open (load + piece table) | 0.57 ms | 5.50 ms |
| Insert per keystroke | 0.03 µs | 0.05 µs |
| Delete per keystroke | 0.09 µs | 0.06 µs |
| Find (count all + first hit) | 672 µs | 7.09 ms |
| Count matches (cached buffer) | 0.72 ms | 7.20 ms |
| Undo 256 edits | 0.02 ms | 0.02 ms |
| Visible rows + highlight per frame (UI simulation) | 0.13 ms | 0.13 ms |
| Caret move through line index (UI simulation) | < 0.01 µs | < 0.01 µs |
| Resident memory (RSS) | 10.2 MB | 27.7 MB |

Release binary 227 KiB; headless selftest 9.0 ms (162 checks); a 5 MB file
opened, rendered and written to PNG in 385.6 ms. Baseline comparison: Python
counts case-insensitive matches in the same 5 MB file in 0.00558 s vs Cody
0.00723 s, so **C+ slower 1.3x** on that scan (honest; CPython's lowercase +
`find` loops are vectorised C).

## How it works

```
apps/cody/src/
  cody_core.hp   public core API (documents, editing, find/regex, line ops, settings, highlighting, indent, brackets, tree, recents)
  cody_engine.hp the shared editor core + selftest + benchmarks + PNG writer
  cody_core.cp   native entry: cody_engine.hp + the SDL3 UI + CLI + main()
  cody_ui.cp     SDL3 window: themes, tabs, sidebar, find bar, palette, preferences, dialogs, editor view
  cody_sdl.hp    SdlSession RAII owner for the SDL window + renderer
  cody_font.h/.m CoreText glyph atlas + native open/save panels (macOS)
  build.sh/ps1
apps/cody/wasm/
  cody_core_wasm.cp  browser entry: cody_engine.hp with CODY_WASM (no SDL, no zlib, no CLI)
  cody_wasm.cp       WebAssembly wrapper: the cp_* exports web/cody.js drives
```

* **Piece table** (`cody_core.cp`) — a document is an ordered list of
  `(start, len, src)` pieces into the immutable original bytes or an
  append-only add buffer (64 KiB chunks). Inserting appends to the add
  buffer and inserts one piece; deleting splits pieces and drops the range;
  neighbours are coalesced. A 5 MB document is one piece until the first edit.
* **Undo / redo** — each edit (or typing burst, via `cody_undo_begin` /
  `cody_undo_end`) pushes a snapshot of the piece list, add-buffer length and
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
* **Line operations** — `cody_line_op` implements duplicate, move, comment
  toggle, indent/outdent, delete and trim on a line selection; the UI maps
  language to comment prefix.
* **Atomic save** — temp file → fsync → rename → fsync directory, with a
  `<file>~` backup and errno-mapped error messages.
* **Highlighting** — `cody_hl_line(lang, line, len, state_in, styles,
  &state_out)` classifies one line and returns the carry state (block
  comment, triple-quoted string, template literal, fenced code). The UI
  keeps a per-line state array invalidated from the edited line.
* **Rendering** — `cody_font.m` rasterises an ASCII glyph atlas of SF Mono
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
* Bracket matching is a plain nesting scan (it does not skip brackets inside
  strings or comments) and is capped at 400k bytes of scan distance.
* Indent detection reads the first 64 KiB of the file and picks the smallest
  space indent it sees; mixed indentation falls back to the majority style.
* The browser build runs the editor core with a page-side canvas and chrome:
  it has no file system (samples and new buffers only), no native panels and
  no settings persistence — those stay in the native SDL3 window.

## Modern C+ in Cody

* **Safe mode by default** — the app builds with `c+ ... --release --default
  --no-werror --sanitize=none` (C+'s default checked mode, no `--legacy-c`), so
  the compiler's borrow/bounds/lifetime checks run on the whole engine. The
  0.4.0-alpha build is clean of `error:`-grade diagnostics (the remaining output
  is `CPLUS-FFI`/`CPLUS-ALIAS`/`CPLUS-PROVENANCE` notes for SDL3/libc FFI).
* **Nullability** — the core API annotates optional values and out-parameters
  with `CPLUS_NULLABLE` throughout (documents, matches, out-buffers, paths).
* **Classes + `drop()` RAII** — `CodyDocRef` (`cody_core.hp`) owns a document
  handle on a scope: every early return in the CLI paths releases it through
  its automatic `drop()`. `SdlSession` (`cody_sdl.hp`) owns the SDL window and
  renderer and tears them down (plus `SDL_Quit`) when `cody_run_gui` returns,
  including the failure paths that used to repeat the teardown.
* **Deterministic arena** — the piece/undo arena is a bump allocator released
  exactly once by `cody_doc_free`; the pinned pointer table stays C-compatible
  so the same code compiles for wasm32.
* **Compiler notes (0.4.0-alpha)** — class methods are lowered for local class
  values and `.hp` headers included by the translation unit's main file; they
  are not lowered through pointer members, so the document itself stays a
  plain struct with free functions, and containers (`vector<...>`) are not
  used inside the shared engine (they would need the arena policy, which is
  not available in the wasm build). The 0.4.0 analyser also flags
  `CPLUS-OWNER` "double free" when two functions in the same file free a local
  of the same name, so the clipboard and atlas buffers use distinct names, and
  the backspace trim goes through `ui_trim_last()` instead of a literal
  `[len - 1]` index.
