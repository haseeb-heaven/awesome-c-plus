# code-editor — a GTK4 code editor in Modern C+

A real desktop code editor: a native **GTK4 + GtkSourceView** window whose
behaviour is written in **Modern C+**, with the same editor core compiled to
**WebAssembly** so it also runs in the browser showcase. Tabs, a file
explorer, syntax highlighting for C+ and six more languages, line numbers,
undo/redo, find & replace, go-to-line, a status bar with line/column and
language, keyboard shortcuts and light/dark themes — no stubs, no toy buffer.

![code-editor editing welcome.cp in the dark theme](../../docs/screenshots/code-editor/editor-dark.png)

| Light theme | Browser build (WebAssembly) |
| --- | --- |
| ![Light theme](../../docs/screenshots/code-editor/editor-light.png) | ![Browser editor](../../docs/screenshots/code-editor/browser.png) |

## What it does

| Area | What it does |
| --- | --- |
| **Window** | `GtkApplicationWindow` (1280×800) with a `GtkPopoverMenuBar` (the same `GMenu` is installed as the macOS menu bar), a flat toolbar, a `GtkNotebook` tab strip, a `GtkPaned` explorer + editor + output layout, a find/replace bar, a go-to-line bar and a status bar |
| **Tabs** | Multiple documents per window: open files, new buffers, close (with a Save / Discard / Cancel prompt when the buffer is dirty), reorder by dragging, next/previous tab via shortcuts, `*` dirty marker in the tab and status bar |
| **File explorer** | `GtkListView` + `GtkTreeListModel` + `GtkTreeExpander` over a root folder, directories first, dotfiles hidden, lazily enumerated; clicking a file opens it in a tab (already-open files are focused, not duplicated). Toggle with `Ctrl/Cmd+B` |
| **Open / save** | `GtkFileDialog` (GTK 4.10+) with a source-file filter; Save writes to the current path, Save As prompts; the title, tab, status bar and language update after the path changes |
| **Syntax highlighting** | GtkSourceView language definitions shipped in `data/language-specs`: **C+** (`.cp`, `.hp` — keywords, types, preprocessor, strings, comments), C, Python, JavaScript, JSON, Markdown and shell; the language is guessed from the file name on open and after Save As |
| **Editing** | Line numbers, current-line highlight, matching-bracket highlight, 4-space tabs, auto-indent, monospace 13px view, undo/redo stack (grouped typing bursts, single-step replace-all) |
| **Find & replace** | `Ctrl/Cmd+F` and `Ctrl/Cmd+H`: match count (`2 of 3`), case toggle (`Aa`), next/previous with wrap-around, Replace and Replace All. The matching runs through the shared C+ `TextSearch` class — the same code the browser build uses |
| **Go to line** | `Ctrl/Cmd+L`: type a line number, Enter jumps the caret there (clamped to the document) and scrolls it into view; offsets come from the C+ `TextBuffer` line index |
| **Status bar** | File name with dirty marker, `Ln X, Col Y`, language name (from the GtkSourceView language), current theme and the tab position (`tab 2/3`) |
| **Themes** | Light (`classic` scheme) and dark (`oblivion` scheme) — the style scheme, the GTK chrome CSS (toolbar, tabs, explorer, find bar, status bar) and the title all switch together (`Ctrl/Cmd+Shift+T` or the Theme button) |
| **Shortcuts** | `Cmd/Ctrl+N` new, `O` open, `S` save, `Shift+S` save as, `W` close tab, `Z` undo, `Shift+Z`/`Y` redo, `F` find, `H` replace, `G` find next, `Shift+G` find previous, `L` go to line, `B` toggle explorer, `Shift+T` theme, `PageUp/PageDown` and `Shift+]`/`Shift+[` switch tabs, `Esc` closes the find bars |
| **Output panel** | Read-only log under the editor: loaded files, saves, find/replace results, go-to-line results and errors (for example a path that cannot be read) |
| **Headless modes** | `--selftest` runs 59 assertions over the C+ core with no display; `--smoke` drives the real window end to end and writes PNG screenshots; `--bench` measures the core |

## Build and run

Requires the **C+ 0.4.0-alpha** toolchain (`c+`), `clang`, `pkg-config`,
**GTK 4.10+** and **GtkSourceView 5**.

```sh
# macOS (Homebrew)
brew install gtk4 gtksourceview
apps/code-editor/build.sh                       # -> bin/code-editor, dist/code-editor-macos-arm64

# Debian / Ubuntu
sudo apt install build-essential pkg-config libgtk-4-dev libgtksourceview-5-dev
apps/code-editor/build.sh
```

Run it:

```sh
apps/code-editor/bin/code-editor                                   # empty buffer
apps/code-editor/bin/code-editor apps/code-editor/samples/welcome.cp
apps/code-editor/bin/code-editor --theme dark --line 20 apps/code-editor/samples/welcome.cp
apps/code-editor/bin/code-editor --explorer-root . apps/code-editor/samples/welcome.cp
```

Options:

```
--data-dir <dir>   language specs (data/language-specs) and styles (data/styles)
--theme dark|light start in the given theme
--line <n>         go to line n after opening
--explorer-root <dir>
--selftest         headless core self-test
--smoke <data-dir> <sample> <saved> <shot.png> [light.png] [explorer-root]
--bench [kb]       headless core benchmark on a synthetic document
--version, --help
```

The data directory defaults to `$CODE_EDITOR_DATA`, then `<exe>/../data`, then
`apps/code-editor/data`, then `./data`.

### Windows

`build.ps1` documents the MSYS2 path (`mingw-w64-x86_64-gtk4`,
`mingw-w64-x86_64-gtksourceview5`, `pkg-config`). It is **not verified** here:
the C+ toolchain ships macOS arm64 and Linux x86_64 packages.

## How it is built

| File | Role |
| --- | --- |
| `src/editor_core.hp` | **Modern C+ core** shared by the native and wasm builds: `TextBuffer` (growable buffer + lazy line index with binary search), `UndoHistory` (128 levels, typing-burst coalescing, single-step replace), `TextSearch` (literal find/count/index/replace-all), `LanguageMap` (file name → language), `SyntaxHighlighter` (per-language line classifier with carried state) |
| `src/gtk4_ui.h` / `src/gtk4_ui.c` | The thin plain-C boundary: the only translation unit that includes `gtk/gtk.h` and `gtksourceview/gtksource.h`. Owns the GTK widgets, tabs, explorer, dialogs, shortcuts, the window screenshot, and an undo stack fed by the buffer's `insert-text`/`delete-range` signals (GtkSourceView 5.22 no longer ships an undo manager) |
| `src/gtk_app.hp` | C+ facade `EditorShell` over the plain-C ABI — no GTK type ever crosses into C+ source |
| `src/main.cp` | `CodeEditorApp`: menus, toolbar, action dispatch, find/replace and go-to-line logic on the shared core, status bar text, theme toggle, `--selftest`, `--smoke`, `--bench` |
| `wasm/editor_core.cp` | wasm facade: 8 documents with per-line highlight-state cache, rendering of visible rows as text + style bytes |
| `wasm/editor_wasm.c` | `cp_*` WebAssembly exports for `web/code-editor.js` |
| `data/language-specs/`, `data/styles/` | GtkSourceView 5 language definitions and style schemes (`cplus.lang` is C+-specific; the others come from GtkSourceView, LGPL-2.1+, see `data/README.md`) |
| `lang-specs/` | Compatibility pointer for the `cplus.lang` spec used by the c-plus PoC |

The C+ analyser never parses a GTK header: `main.cp` sees only `gtk4_ui.h`
through `gtk_app.hp`, whose functions take opaque handles and copied strings.

## Try it in the browser

![code-editor running as WebAssembly in the showcase](../../docs/screenshots/code-editor/browser.png)

`web/build-wasm.sh code-editor` lowers `wasm/editor_core.cp` — the same
`src/editor_core.hp` classes — to C and compiles it for wasm32 with the repo's
freestanding libc, producing `web/wasm/code-editor.wasm` (37 KiB). Open
`web/index.html?app=code-editor`, or the card in the showcase gallery.

The page (`web/code-editor.js`) draws the rows the core renders (`cp_render`),
paints line numbers, the caret, the selection and the find-match band, and
sends every edit back (`cp_insert`, `cp_erase`, `cp_replace`, `cp_undo`,
`cp_redo`, `cp_find`, `cp_count`, `cp_replace_all`, `cp_offset_at`). It opens
six sample tabs (C+, Python, JavaScript, JSON, Markdown, shell), has tabs,
find/replace with match case, go-to-line, undo/redo, light/dark theme, Open
(file picker), New and Save (downloads the current buffer).

## Tests

```sh
python3 -m pytest tests/code-editor/test_code_editor.py -q     # 14 tests
node tests/wasm/smoke.mjs                                       # node: wasm core
node tests/wasm/code_editor_browser.mjs .                       # headless Chrome
```

The pytest suite covers the 59 `--selftest` checks, the full `--smoke` window
run (menus, tabs, explorer, language detection for all seven sample types,
find, replace, undo/redo, go-to-line, themes, screenshots, save-as), the
Modern C+ source style and the wasm registration. See
[tests/code-editor/README.md](../../tests/code-editor/README.md).

## Benchmark

`python3 benchmarks/code-editor/bench.py` — results in
[benchmarks/code-editor/results.md](../../benchmarks/code-editor/results.md).
Headline numbers (Apple silicon, arm64):

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Open (text load + line index) | 0.11 ms | 1.18 ms |
| Insert per keystroke | 6.5 µs | 78.0 µs |
| Count matches (case-insensitive) | 0.52 ms | 5.12 ms |
| Syntax highlight whole document | 19.2 ms | 189 ms |
| Line/column lookup | 0.05 µs | 0.08 µs |
| Render frame, 40 rows | 0.08 ms | 0.08 ms |

The 5 MB case-insensitive match count runs at parity with CPython's
`str.lower().count` (5.12 ms vs 5.20 ms, C+ faster 1.02x). Release binary:
209,368 bytes; headless selftest: 28 ms for 59 checks.

## Limits

- GtkSourceView 5.22 in Homebrew ships no language definitions, so the seven
  specs and two style schemes are committed under `data/` (≤ 17 KB each).
- Undo/redo is kept by the GTK shell (GtkSourceView 5.22 dropped its undo
  manager); the C+ core's own `UndoHistory` is what the wasm build and the
  `--selftest` use.
- The core buffer is a flat byte array: keystrokes on a 5 MB file move the
  tail (78 µs), which is well inside a frame but not a piece table.
- Find is literal (no regex); tabs are fixed at 4 spaces; there is no
  selection-aware Replace All indentation logic.
