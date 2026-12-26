# theos-reader — production desktop reader

A fast, native desktop reading application written in C+. Text files are
memory-mapped (zero copy), every line is indexed in 1024-line pages with O(1)
random access, and the visible window is laid out into a reusable arena each
frame. It opens TXT, Markdown, HTML and EPUB documents, paginates wrapped
lines, navigates a hierarchical table of contents, searches in-document,
persists bookmarks, highlights, reading position, settings, window geometry
and a recent-documents library, and ships a native macOS menu bar.

| Reading view | Search |
| --- | --- |
| ![theos-reader reading the sample book](../../docs/screenshots/theos-reader/theos-reader.png) | ![theos-reader search](../../docs/screenshots/theos-reader/theos-reader-search.png) |
| **Contents (hierarchical TOC)** | **Library / recent** |
| ![theos-reader TOC](../../docs/screenshots/theos-reader/theos-reader-toc.png) | ![theos-reader library](../../docs/screenshots/theos-reader/theos-reader-library.png) |
| **Paged mode** | **Dark theme** |
| ![theos-reader paged mode](../../docs/screenshots/theos-reader/theos-reader-paged.png) | ![theos-reader dark theme](../../docs/screenshots/theos-reader/theos-reader-dark.png) |

## Feature + compatibility matrix

| Area | Status | Notes |
| --- | --- | --- |
| Document import — plain text | ✅ | UTF-8/ASCII fast path via `mmap`; UTF-8 BOM stripped; UTF-16 LE/BE BOM decoded; CRLF and lone-CR normalized. |
| Document import — Markdown | ✅ | `.md` / `.markdown` / `.mdown` / `.mkd`; ATX headings `#`…`######` become the TOC hierarchy. Markdown is read as text (no inline styling). |
| Document import — HTML | ✅ | `.html` / `.htm` / `.xhtml` tag-stripped to text; `<script>`/`<style>` dropped; block tags → paragraphs; entities decoded; `<h1>`…`<h6>` → TOC headings; `<title>` used as document title. |
| Document import — EPUB | ✅ | ZIP (stored + deflate via zlib) with `META-INF/container.xml` → OPF spine order; XHTML chapters converted to text with heading TOC; `<dc:title>` as book title. DRM-encrypted EPUBs are rejected with a clear message. |
| Unsupported formats | ✅ (clear error) | PDF, DOC/DOCX, MOBI/AZW/AZW3, DJVu, RTF and binary files fail with exit code 2 and a message naming the problem. |
| Error handling | ✅ | Missing file, permission-denied/locked file, empty file, directory, binary data, corrupt EPUB, DRM EPUB, ZIP64 EPUB, HTML without text → non-zero exit (`2`) + specific stderr reason. |
| Pagination | ✅ | Row-based pagination with word wrap to the window column count; `--pages` / `--page N [--page-size R] [--page-cols C]` headless; GUI paged mode with page number, page count and progress strip. |
| TOC / navigation | ✅ | Hierarchical headings (levels 1–6); `--toc` (`line<TAB>level<TAB>title`), `--chapters` (top-level), GUI Contents panel with keyboard + mouse, `n`/`p` next/previous chapter in the GUI. |
| In-document search | ✅ | Case-insensitive full-text search (`--search`, `/` or ⌘F in GUI); live results with match counter; Enter / Shift+Enter next/previous with wrap-around. |
| Bookmarks / highlights | ✅ | Persisted per document (`marks/<hash>.tsv`) across runs; four highlight colors; `--bookmark-add/remove/toggle/list`, `--highlight-add/remove/list`, `--clear-marks`; GUI `b` / `h` / `H`, `[` / `]`, and a marks panel. |
| Reading position restore | ✅ | Saved on quit, on change (debounced) and on `--goto`; restored on the next open (`--no-restore` to ignore). Position is line + wrapped-row offset. |
| Library / recent list | ✅ | Most-recent-first library with title, format, progress, timestamp and missing-file flag; `--library`, `--recent N`, `--import <file\|dir>`, `--library-remove`, GUI Library panel (`o`/⌘O) including missing entries. |
| Settings persistence | ✅ | `~/.config/theos-reader/settings.ini`: theme, font scale, line spacing, page mode, wrap, window position/size/maximized, last document. `--settings`, `--get`, `--set key=value`, `--reset-settings`; GUI changes save immediately. |
| Themes | ✅ | `light`, `sepia`, `dark`, `night`. GUI `c` cycles; `--set theme=…`. |
| Keyboard shortcuts | ✅ | Full set below, plus help overlay (`F1` / ⇧⌘/). |
| Large documents | ✅ | O(1) line-page lookup, O(1) page-index array, binary-searched wrap prefix, linear mmap search. A 2.2 MB / 30.5k-line book opens + indexes in ~14 ms and jumps to any page in ~16 ms (see benchmarks). |
| Window state | ✅ | Position, size and maximized state restored, clamped to the current display's usable bounds; minimum window size 520×360. |
| macOS menus | ✅ | Native AppKit menu bar: App (About/Hide/Quit), File (Open Library…, Close Window), Edit (Find…, Find Next, Find Previous), View (Contents, Paged Reading Mode, Bigger/Smaller/Actual Text Size, Theme, Full Screen), Bookmarks (Toggle Bookmark/Highlight, Next/Previous Bookmark, Bookmarks & Highlights), Help (Keyboard Shortcuts). |
| Headless capture | ✅ | `--gui-shot out.bmp [--actions a;b]` renders real UI states (reading, search, TOC, library, themes, paged) to a BMP for screenshots and tests without needing screen-recording access. |
| Linux | ⚠️ partial | `build.sh` builds the same SDL3 core + GUI with pkg-config/system SDL3 and zlib; the native menu bar and window-state save path are macOS-only. No Linux release asset is published. |
| Windows | ❌ unsupported | `build.ps1` documents the SDL3 build command; no Windows binary or CI is shipped. |

### Honest gaps

* Text is rendered with the SDL3 debug bitmap font (8×8, ASCII); common UTF-8
  punctuation (em/en dashes, curly quotes, ellipsis, bullets) is folded to
  ASCII for display and other non-ASCII characters show as `?`. There is no
  font shaping or CJK/RTL layout.
* Markdown inline formatting and HTML CSS/images are flattened to text.
* EPUB ZIP64 archives are rejected with an explicit message; DRM-protected
  EPUBs are rejected by design. EPUB 3 `<nav>` documents are not read — the
  TOC comes from chapter headings (a heading is generated from the chapter
  title when missing).
* Bookmarks and highlights are line-granular (no character-range selection
  with the mouse).
* Search is a linear case-insensitive scan (very fast on this size, but caps
  at 65,536 matching lines for the results list) and has no regex mode.
* On very large documents, resizing the window rebuilds the wrap prefix
  linearly on each column-width change.
* The live-window GUI check cannot use `winid`/`screencapture` on a machine
  without Screen Recording permission; the test suite verifies real rendering
  through `--gui-shot` and checks that the live window process stays up.

## Why C+?

The index, wrap/pagination engine, importers (text/Markdown/HTML/EPUB with
zlib), state stores, search and the SDL3 UI live in `src/theos_core.cp` with
its API declared in `src/theos_core.h`, compiled by the C+ driver in default
checked mode (`c+ build --release`) on the C+ stdlib SDL3 facade
(`stdlib/gfx_sdl3.hp`, `stdlib/input.hp`). The macOS menu bar is a small
Objective-C shim (`src/theos_menu.m`) that dispatches the same command IDs the
C+ UI handles for keyboard shortcuts.

## How it works

* **mmap text** — `open` + `mmap(PROT_READ, MAP_PRIVATE)` for plain text:
  zero copies of the file. HTML/EPUB and re-encoded text are normalized into
  one owned UTF-8 buffer. The index always reads the same `data/size` pair.
* **Paged line index** — line descriptors `(offset, length)` live in 1024-line
  pages *and* a page-pointer array, so any line is O(1).
* **Wrapping + pagination** — a cumulative wrapped-row prefix array (uint32
  per line) maps rows ↔ lines in O(log n); word wrap prefers the last space
  within the column budget. Page *N* is rows `[N*R, (N+1)*R)`.
* **Arena-backed layout** — `theos_fill_rows` resets a 16 KiB-page arena each
  frame and allocates one row descriptor per visible wrapped row; no per-frame
  `malloc`.
* **Search** — case-insensitive scan over the contiguous buffer maps byte hits
  back to line numbers by binary search over the line index; matches are kept
  for next/previous navigation.
* **State** — `settings.ini`, `library.tsv` and `marks/<fnv64(path)>.tsv` are
  written atomically (`*.tmp` + `rename`) under `$THEOS_STATE_DIR` or
  `~/.config/theos-reader`.
* **GUI** — SDL3 window/renderer; row text at the configured font scale,
  chrome at 1×; panels for Contents, Library, Marks and Help; paged mode with
  progress strip; window position/size saved on exit.

## Usage

```sh
theos-reader <file>                          # open the reader window
theos-reader <file> --stats                  # bytes / lines / chapters / format / title
theos-reader <file> --chapters               # top-level chapter list (line<TAB>title)
theos-reader <file> --toc                    # full hierarchy (line<TAB>level<TAB>title)
theos-reader <file> --search fuzzy           # matching lines (1-based) + matches=N
theos-reader <file> --pages [--page-size R] [--page-cols C]
theos-reader <file> --page N [--page-size R] [--page-cols C]
theos-reader <file> --goto 300 | --goto 50%  # jump to line or percent, persists
theos-reader <file> --position               # saved reading position
theos-reader <file> --bookmark-add 100       # bookmarks / highlights (1-based)
theos-reader <file> --bookmarks
theos-reader <file> --highlight-add 100 blue
theos-reader <file> --highlights
theos-reader <file> --clear-marks
theos-reader <file> --no-restore             # ignore saved position
theos-reader <file> --bench-scroll [N]       # frame layout timing
theos-reader <file> --bench-open             # open + index timing
theos-reader <file> --selftest               # headless index/layout/state checks
theos-reader --library                       # recent documents + progress
theos-reader --recent [N]                    # paths of most recent documents
theos-reader --import <file|dir>             # validate + add to library
theos-reader --library-remove <path>
theos-reader --settings | --get key | --set key=value | --reset-settings
theos-reader <file> --gui-shot out.bmp [--actions "toc;theme:dark;goto:100"]
theos-reader --version | --help
```

Highlight color names: `yellow`, `green`, `blue`, `pink`.

Settings keys: `theme` (`light|sepia|dark|night`), `font_scale` (1–3),
`line_spacing` (100–250 %), `page_mode` (0|1), `wrap` (0|1), `window_x`,
`window_y`, `window_w` (480–8000), `window_h` (320–6000),
`window_maximized` (0|1), `last_document`.

### Keyboard shortcuts (window)

| Keys | Action |
| --- | --- |
| `Space` / `PgDn` / `j` / `Down` | next page (paged mode) or scroll down |
| `Shift+Space` / `PgUp` / `k` / `Up` | previous page / scroll up |
| `g` / `Home` · `G` or `End` | top · bottom |
| `n` / `p` | next / previous chapter |
| `t` · `⌘T` | Contents panel (↑/↓, Return, Esc, click) |
| `o` · `⌘O` | Library / recent panel |
| `/` or `⌘F` | Find bar (Enter next, Shift+Enter previous, Esc close) |
| `⌘G` / `⇧⌘G` | find next / previous |
| `b` · `⌘B` | toggle bookmark on the top line |
| `[` / `]` | previous / next bookmark |
| `B` · `⇧⌘B` | bookmarks & highlights panel |
| `h` / `H` | toggle highlight / cycle highlight color |
| `+` / `-` · `⌘+` / `⌘-` · `⌘0` | text size up/down · reset |
| `,` / `.` | line spacing down / up |
| `P` · `⌘P` | toggle paged reading mode (←/→ turn pages) |
| `c` · `⇧⌘T` | cycle theme (light → sepia → dark → night) |
| `F11` / `Ctrl+⌘F` | full screen |
| `F1` / `⌘/` | keyboard shortcut overlay |
| `Esc` | close panel, or quit |
| `⌘W` / `⌘Q` | close window / quit |

### State files

```
$THEOS_STATE_DIR (default ~/.config/theos-reader)/
  settings.ini            persisted settings + window geometry
  library.tsv             path, title, format, bytes, lines, line, row, percent, last_opened, seq
  marks/<fnv64(path)>.tsv bookmarks (B) and highlights (H line color)
```

## Build

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh          # -> bin/theos-reader and dist/theos-reader-macos-arm64 (macOS arm64)
```

macOS compiles the menu-bar shim (`src/theos_menu.m`) with clang and links
Cocoa, zlib and SDL3 (`brew install sdl3`). Linux uses the pkg-config or
system SDL3 + zlib (`-lSDL3 -lz`) and builds the same core + window without the
macOS menu bar. Windows is documented in `build.ps1` (not shipped).

## Tests

```sh
python3 -m pytest tests/theos-reader/test_theos_reader.py -q    # 26 tests
```

Covers the C+ selftest (21 checks), CLI reading, every error path, encodings,
Markdown/HTML/EPUB import (including corrupt and DRM archives), pagination and
wrapped pagination, persisted bookmarks/highlights/position/settings,
library/recent/import (including directories and missing files), a multi-MB
large-document timing test, and macOS GUI rendering states via `--gui-shot`.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (arm64, macOS 27.2.1) with
`python3 benchmarks/theos-reader/bench.py`. Baseline: the Python reader in
`benchmarks/compare/baselines/theos_reader_py.py` (mmap + line-index + same
42-row layout loop). Full data and notes: [results.md](../../benchmarks/theos-reader/results.md).

| Metric | C+ | Python baseline | Verdict |
| --- | --- | --- | --- |
| Open + index a 2.2 MB / 30.5k-line book (CLI median) | 13.93 ms | 31.59 ms | **C+ faster 2.3x** |
| Layout 42 rows/frame (20,000 frames, avg) | 2.134 µs | 6.377 µs | **C+ faster 3.0x** |
| Frame layout throughput | 19,677,661 rows/s | 6,586,021 rows/s | **C+ faster 3.0x** |
| Open + index the 224 KB / 1.4k-line sample (CLI median) | 9.59 ms | — | — |
| Wrap index + total page count on the 2.2 MB book | 15.99 ms | — | — |
| Page jump to page 500 (process start + wrapped page fetch) | 16.31 ms | — | — |
| In-document search over the 2.2 MB book (15,000 matching lines) | 52.33 ms | — | — |
| Peak RSS for `--stats` on the 2.2 MB book | 10.3 MB | — | — |
| GUI first rendered frame (launch → captured frame) | 311.9 ms | — | — |
| Idle RSS / CPU | 84.2 MB / 1.8 % | — | — |
| Release binary (`bin/theos-reader`) | 227,584 bytes | — | — |
