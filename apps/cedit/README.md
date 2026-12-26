# cedit — a FullBleed-style Markdown editor in modern C+

A native SDL3 Markdown editor written in C+ (`cedit.cp` + three pure-C+
headers), inspired by [FullBleed](https://fullbleed.app/): source, split and
preview modes, live Markdown highlighting, a rendered preview, find & replace
with match-case, a heading outline, dark/light themes, slash commands and HTML
export. Everything is built from scratch on SDL3's renderer — no GUI toolkit,
no web view, no scripting runtime.

![cedit split view](../../docs/screenshots/cedit/split.png)

*Split view (dark): highlighted source on the left, rendered preview on the
right, heading outline in the sidebar. More screenshots in
[`docs/screenshots/cedit/`](../../docs/screenshots/cedit/) and a three-state
walkthrough in
[`docs/screenshots/cedit/demo.gif`](../../docs/screenshots/cedit/demo.gif).*

## Build and run

```sh
# from the repo root; needs the C+ compiler (CPLUS, ~/.capy/work/cplus-sdk-0.4.0/bin/c+ or c+ on PATH)
# and SDL3 development files (pkg-config sdl3)
bash apps/cedit/build.sh                 # -> apps/cedit/bin/cedit + dist/cedit-<os>-<arch>
bash apps/cedit/run.sh tests/cedit/fixtures/demo.md   # build-if-needed and launch
apps/cedit/bin/cedit demo.md             # or run the built binary directly
```

`apps/cedit/build.sh` compiles `apps/cedit/src/cedit.cp` to `apps/cedit/bin/cedit`
using `--release --default --no-werror --sanitize=none`, and copies the release
binary to `dist/cedit-<os>-<arch>` (`--debug` skips the copy). The only system
dependency beyond libc is SDL3 (3.2+; tested with 3.4.22 on macOS arm64).
`build.ps1` documents the Windows command line (SDL3 via vcpkg); it was not run
on Windows here.

## What works

| Area | Status |
| --- | --- |
| Open, edit, save Markdown files | `cedit file.md`; `Cmd/Ctrl+S` saves; dirty `*` marker in the title |
| Source pane | Line numbers, current-line band, block cursor, selection, horizontal + vertical scroll, UTF-8-aware caret movement |
| Live syntax highlighting | Markdown headings, markers, bold/italic/strike, inline code, links, quotes, lists, fences; code fences highlighted with comments/strings/numbers/keywords for a focused language set (C/C++/C+, JavaScript/TypeScript, Python, Shell, Rust, Go, JSON, SQL) and generic string/number/comment highlighting otherwise |
| Preview pane | Headings (1–6), paragraphs, **bold**, *italic*, `inline code`, ~~strikethrough~~, [links](https://example.com), fenced code blocks with highlighting, unordered/ordered/nested lists, task lists (`- [ ]` / `- [x]`), blockquotes, GitHub alerts (`[!NOTE]`, `[!TIP]`, `[!IMPORTANT]`, `[!WARNING]`, `[!CAUTION]`), GFM tables with alignment, horizontal rules |
| View modes | Source, Split (source \| preview), Preview; top-bar buttons or `Cmd/Ctrl+1/2/3`; split toggles with `Cmd/Ctrl+\` |
| Find & replace | `Cmd/Ctrl+F` find, `Cmd/Ctrl+H` replace; literal search, **Match case** toggle, Next (wraps), Replace All; Tab switches fields, Enter runs the active field, Esc closes |
| Outline | Sidebar lists headings from the parsed document; clicking a heading jumps the source caret to it |
| Themes | Dark and light; `Cmd/Ctrl+T` or the top-bar button |
| Slash commands | Type `/` on an empty line: Heading 1/2/3, Bullet list, Numbered list, Task list, Code block, Quote, Note alert, Table, Horizontal rule; type to filter, Up/Down + Enter or click |
| HTML export | `Cmd/Ctrl+E` writes `<file>.html` beside the Markdown file; `--export in.md out.html [--light]` works headlessly; self-contained CSS, escaped text/attributes, dark or light body class |
| Undo / redo | `Cmd/Ctrl+Z` and `Cmd/Ctrl+Shift+Z` (snapshot history, 96 steps) |
| Mouse | Click/drag in source, outline jumps, top-bar buttons, find buttons, slash palette, wheel scroll in both panes |
| Untrusted text | Every buffer mutation clamps offsets, all allocations are checked, NUL bytes are dropped on load, HTML is escaped, UTF-8 stepping never splits a codepoint, malformed Markdown never overruns |

### Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Cmd/Ctrl+S` | Save |
| `Cmd/Ctrl+E` | Export HTML next to the source file |
| `Cmd/Ctrl+F` / `Cmd/Ctrl+H` | Find / Find + Replace bar |
| `Cmd/Ctrl+T` | Toggle dark / light theme |
| `Cmd/Ctrl+B` | Toggle outline sidebar |
| `Cmd/Ctrl+\` | Toggle split view (source ↔ source + preview) |
| `Cmd/Ctrl+1` / `2` / `3` | Source / Split / Preview |
| `Cmd/Ctrl+Z` / `Cmd/Ctrl+Shift+Z` | Undo / Redo |
| `Cmd/Ctrl+A` | Select all |
| Arrow keys, Home/End, PageUp/PageDown, Backspace, Delete, Enter, Tab | Editing (Shift extends the selection; Ctrl+Home/End jump to document ends; Tab inserts two spaces) |
| Esc | Close the find bar, slash palette or clear the selection |

## Not implemented (from the FullBleed feature list)

These are **not** built; nothing here claims otherwise:

- **Visual / WYSIWYG editing** — editing happens in the syntax-highlighted
  source pane; the preview is rendered read-only.
- **200+ language syntax highlighting** — highlighting inside code fences
  covers the focused language set above plus generic strings/numbers/comments.
- **Math (LaTeX/KaTeX) and Mermaid diagrams** — shown as plain code blocks.
- **Regex find & replace** — search and replace are literal; only match-case is
  supported. There is also no replace-one button (Next + Replace All only).
- **Folder sidebar / file browser** — the sidebar shows the document outline;
  files are opened from the command line (no open dialog, no recent files).
- **Inline images** — `![alt](url)` is parsed as a link with a leading `!`;
  images are not fetched or rendered in the preview/export.
- **Setext headings, reference links, footnotes, raw HTML blocks** — not
  parsed.
- **Export formats other than HTML** — no PDF, no print stylesheet.
- **Multiple tabs/windows, settings persistence, custom themes, auto theme
  from the OS** — one document per process, manual dark/light toggle.
- **Auto-pair, list continuation on Enter, smart paste** — not implemented.
- **Word/character count** — the status bar shows line, column, line count,
  byte count and selection size.

## Screenshots (captured from real proof runs)

| File | What it shows |
| --- | --- |
| [`docs/screenshots/cedit/split.png`](../../docs/screenshots/cedit/split.png) | Dark split view after the scripted edit and replace: highlighted source + live preview + outline |
| [`docs/screenshots/cedit/preview.png`](../../docs/screenshots/cedit/preview.png) | Light preview-only mode: headings, inline styles, lists, task list, highlighted code fences |
| [`docs/screenshots/cedit/lower.png`](../../docs/screenshots/cedit/lower.png) | Light preview scrolled down: blockquote, note alert, aligned table, horizontal rule |
| [`docs/screenshots/cedit/demo.gif`](../../docs/screenshots/cedit/demo.gif) | Sliding GIF through those three captured frames |
| [`docs/screenshots/cedit/export-demo.html`](../../docs/screenshots/cedit/export-demo.html) | The HTML written by `--proof` for the same fixture |

The PNGs/GIF are converted from 1440×920 BMPs that `cedit --proof` captures
from its own SDL renderer under `SDL_VIDEODRIVER=dummy`.

## Headless proof mode

```sh
SDL_VIDEODRIVER=dummy apps/cedit/bin/cedit --proof \
    --fixture tests/cedit/fixtures/demo.md \
    --html out.html \
    --shot-split split.bmp --shot-preview preview.bmp --shot-lower lower.bmp \
    --out-md edited.md
```

The proof run loads the fixture, types a heading through the same text-input
function the window uses, replaces `alpha` → `omega` with match-case (and
checks that the capitalised `Alpha` survives), toggles split and theme,
runs a slash command (`/` → `head` → Heading 2), exercises undo/redo, exports
HTML, renders the split/preview/scrolled-preview views and screenshots them.
It prints one machine-readable line and exits non-zero if any check fails:

```
CEDIT_PROOF ok=1 fixture=tests/cedit/fixtures/demo.md lines=53 headings=7 outline=8 replaced=2 case_sensitive=1 typed=1 split_toggle=1 theme_toggle=1 html_bytes=4565 html_checks=14 shots=3 slash=1 undo_redo=1
```

Additional modes:

```sh
apps/cedit/bin/cedit --export in.md out.html [--light]   # headless export, no window
apps/cedit/bin/cedit --version
apps/cedit/bin/cedit --help
```


## Benchmark

Headless HTML export (`cedit --export in.md out.html`) versus pandoc on the
same input, median of 10 runs (5 for the 40x fixture), in
[benchmarks/cedit/results.md](../../benchmarks/cedit/results.md):

| Input | Source bytes | cedit (C+) ms | pandoc ms |
| --- | ---: | ---: | ---: |
| demo.md | 756 | 6.78 | 40.12 |
| large.md (40x fixture) | 30,320 | 6.27 | 171.11 |

Reproduce with `python3 benchmarks/cedit/bench.py`.

## Tests

```sh
bash tests/cedit/run_tests.sh
# or: python3 -m pytest tests/cedit -q
```

The script builds `tests/cedit/test_core.cp` against `apps/cedit/src/*.hp` with `c+` (no SDL needed) and runs 83
core assertions, builds the GUI binary, runs the proof mode under the SDL
dummy driver, validates the exported HTML, checks the three BMP screenshots,
exports a nasty fixture (`<script>`, broken UTF-8, unterminated fence) to prove
escaping, and verifies the proof fails on an empty fixture. Last run:

```
CEDIT_CORE_TESTS passed=83 failed=0
...
CEDIT_PROOF ok=1 fixture=.../demo.md lines=53 headings=7 outline=8 replaced=2 case_sensitive=1 typed=1 split_toggle=1 theme_toggle=1 html_bytes=4565 html_checks=14 shots=3 slash=1 undo_redo=1
CEDIT_TESTS passed=38 failed=0
```

## Layout

```
apps/cedit/
  src/cedit.cp          SDL3 app: layout, rendering, input, proof mode, main
  src/cedit_text.hp     buffer, UTF-8 caret, undo/redo, find & replace, file I/O
  src/cedit_md.hp       Markdown block parser, inline spans, HTML export, outline
  src/cedit_hl.hp       Markdown + code-fence syntax highlighter
  build.sh              macOS / Linux build (bin/cedit, dist/cedit-<os>-<arch>)
  build.ps1             Windows build notes (SDL3)
  run.sh                build-if-needed and launch
  bin/cedit             built binary (git-ignored)
  dist/                 committed release binary (macOS arm64)
tests/cedit/
  test_core.cp          headless core assertions (no SDL)
  run_tests.sh          full test runner (core + proof + export checks)
  test_cedit.py         pytest entry point for run_tests.sh
  fixtures/demo.md      proof fixture
docs/screenshots/cedit/ PNGs, GIF and exported HTML from real proof runs
```

## Markdown support

- **Blocks**: ATX headings `#`…`######`, paragraphs, fenced code blocks
  (```` ``` ```` or `~~~`) with info string, unordered lists (`-`, `*`, `+`)
  and ordered lists (`1.`, `1)`), nested lists by two-space indent, task list
  items, blockquotes (`>`), GitHub alerts (`> [!NOTE]` etc.), GFM tables with
  `:---` / `:---:` / `---:` alignment, horizontal rules (`---`, `***`, `___`).
- **Inline**: `**bold**` / `__bold__`, `*italic*` / `_italic_`, `` `code` ``,
  `~~strike~~`, `[label](url)`, backslash escapes. Emphasis can nest (depth
  cap 8).

## C+ features exercised

- Header-only modules with include guards, shared by the app and the tests.
- Bounded dynamic buffers (`CeditBuf`) with explicit `reserve`/`append`/
  overflow checks and deterministic cleanup (`md_drop`, `cd_drop`, `pcb_free`).
- Out-parameter locals initialised up-front (the C+ lifetime checker rejects
  uninitialised out-params), checked `malloc`/`realloc` results, single-exit
  `FILE*` handling.
- `nullptr` for nullable values, explicit `(T *)0` sentinels for struct
  fields and comparisons.
- UTF-8-aware text model: caret and selection always step full codepoints.
- C interop with SDL3 (events, renderer, textures-of-nothing: pure immediate
  drawing) behind a thin `static inline` helper layer.
