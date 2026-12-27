# cwriter — rich-text document editor

A professional desktop document editor written in **Modern C+**: headings, **bold** / *italic* / <u>underlined</u> runs, bullet and numbered lists, alignment, tables, images, find & replace, undo/redo, real pagination, print preview, and import/export with Markdown, HTML, RTF and its own lossless `.cwd` format.

| Editor window | Page 2 (image + tables) | Print preview |
| --- | --- | --- |
| ![cwriter editing the field guide](../../docs/screenshots/cwriter/cwriter-window.png) | ![cwriter page 2](../../docs/screenshots/cwriter/cwriter-page2.png) | ![cwriter print preview](../../docs/screenshots/cwriter/cwriter-preview.png) |

## Why C+?

The whole editor is one pipeline written in C+ 0.4.0-alpha (safe mode, no legacy mode): a plain document model, a deterministic paginator driven by real TrueType metrics (`stb_truetype`), and an SDL3 renderer that draws exactly what the exporters emit. Nothing is mocked: the page you see in the window is the same layout the PNG export renders, and every format converter is exercised by the test-suite.

* `src/cwriter_core.cp` — document model, editing operations, undo/redo, search/replace, statistics, file I/O
* `src/cwriter_io.cp` — `.cwd` JSON codec, Markdown and HTML importers, Markdown/HTML/RTF/plain-text exporters
* `src/cwriter_layout.cp` — TrueType font metrics, word wrap, pagination, tables, images, caret mapping, hit testing
* `src/cwriter_render.cp` — glyph atlas (stb_truetype bitmaps → SDL3 textures), page renderer, headless PNG export, interactive editor window
* `src/cwriter_mem.cp` — allocation helpers
* `src/main.cp` — CLI, self-tests

## Features

* **Formatting** — bold, italic, underline per character; headings (H1–H3 plus H4 from imports); left / center / right alignment; bullet and numbered lists with automatic numbering; tables with per-cell styled text and wrapped rows; images with automatic aspect ratio and a missing-file placeholder.
* **Editing** — click to place the caret, drag or Shift+arrows to select, typing, Backspace/Delete, Enter (new paragraph, list continuation, exits on empty list item), arrow keys across lines/blocks/tables, Home/End, Cmd+A, Cmd+B/I/U, Cmd+Z / Cmd+Shift+Z, Cmd+S, Cmd+F find & replace bar, Cmd+P print preview.
* **Pagination** — A4 pages (794×1123 px at 96 dpi, 72 px margins), keeps headings with following content, moves whole table rows and images across page breaks, draws page footers ("Page N of M").
* **Print preview** — all pages laid out two per row at half scale (`Preview` toolbar button or Cmd+P).
* **Find & replace** — case-insensitive search across blocks and table cells, highlighted matches, Next / Replace / All, replace-all as one undo step.
* **Undo/redo** — snapshot-based history (200 steps) covering every edit, including import-time edits and replace-all.
* **Formats** — lossless `.cwd` JSON, Markdown (import + export), HTML (import + export), RTF export, plain-text export.
* **CLI** — convert, render pages to PNG, dump the laid-out lines, statistics, find, replace, validate, self-test.

## Build and run

Requirements: macOS (arm64) or Linux with the C+ 0.4.0-alpha toolchain, SDL3 development libraries, and a system TrueType font (Georgia/Arial on macOS; DejaVu or Liberation on Linux).

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
cd apps/cwriter
./build.sh                        # -> bin/cwriter and dist/cwriter-macos-arm64
./bin/cwriter samples/welcome.md  # open the editor window
```

Linux: install `sdl3` (`pkg-config --cflags sdl3` is used when available) and run `./build.sh`. Windows: the C+ 0.4.0-alpha release includes Windows compiler archives, but cwriter needs SDL3 development/import libraries and has no native Windows port; `build.ps1` exits non-zero with that explanation. The document core is portable C+.

Root build: `bash scripts/build-all.sh cwriter` (from the repository root) builds this project and installs the release binary at `apps/cwriter/dist/cwriter-macos-arm64`.

## Usage

```text
cwriter [<document>]                         open the editor (new document if omitted)
cwriter --convert <in> --to <fmt> [-o <out>] convert: cwd | md | html | rtf | txt
cwriter --render <in> --png <out> [--page N | --preview] [--zoom Z]
cwriter --layout <in> [--page N]             laid-out lines as TSV
cwriter --stats <in>                         document statistics (JSON)
cwriter --find <in> <query>                  list matches (case-insensitive)
cwriter --replace <in> <query> <text> [-o out]
cwriter --check <in>                         validate a document
cwriter --selftest                           built-in test suite (70 checks)
cwriter --version | --help
```

Input format is chosen by extension: `.cwd` / `.json`, `.md` / `.markdown`, `.html` / `.htm`.

Examples:

```sh
# convert a Markdown handbook to the editable native format, then to HTML and RTF
cwriter --convert samples/welcome.md --to cwd -o welcome.cwd
cwriter --convert welcome.cwd --to html  -o welcome.html
cwriter --convert welcome.cwd --to rtf   -o welcome.rtf

# find and replace across the document (case-insensitive, all matches)
cwriter --replace samples/welcome.md cwriter CWriter -o updated.cwd

# headless rendering: a single page, a zoomed page, or the print-preview grid
cwriter --render samples/welcome.md --png page1.png --page 1
cwriter --render samples/welcome.md --png half.png --zoom 0.5
cwriter --render samples/welcome.md --png preview.png --preview --zoom 0.45

# GUI screenshot of the live window (opens, renders, saves the frame, exits)
cwriter samples/welcome.md --gui-shot window.png
```

Editor toolbar: `B I U | H1 H2 H3 P | List 1. List | Left Center Right | Table Image | Undo Redo | Find | MD HTML RTF Save | Preview`.

## Files and formats

| Extension | Read | Write | Notes |
| --- | --- | --- | --- |
| `.cwd` (JSON) | yes | yes | lossless native format; `format: "cwriter-document"`, version 1 |
| `.md` | yes | yes | headings, lists, tables, images, `**bold**`, `*italic*`, `<u>`, links (text kept), `<center>` blocks |
| `.html` | yes | yes | semantic HTML subset (h1–h4, p, ul/ol/li, table, img, b/strong, i/em, u, align, entities) |
| `.rtf` | no | yes | fonts, sizes, bold/italic/underline, alignment, lists, tables (images become placeholders) |
| `.txt` | no | yes | plain-text export |

## Self-test and tests

```sh
./bin/cwriter --selftest     # SELFTEST PASS 70/70
python3 -m pytest tests/cwriter -q        # from the repository root
bash scripts/test-all.sh cwriter
```

`tests/cwriter/` covers unit (the 70 built-in self-test checks), integration (format conversion, golden Markdown/HTML exports, layout geometry, find/replace), end-to-end (headless PNG page renders verified pixel-by-pixel for ink and colour, live GUI window capture on macOS) and negative cases (malformed `.cwd` documents, unknown options, missing files, out-of-range pages, unsupported formats). See [tests/cwriter/README.md](../../tests/cwriter/README.md).

## Benchmark

Measured on the shared MacBook Pro (arm64) with `python3 benchmarks/cwriter/bench.py`; the input is a generated 189,146-byte Markdown document (600 sections, tables and lists) that paginates to 115 A4 pages.

| Stage | Median time | Throughput |
| --- | ---: | ---: |
| Markdown → `.cwd` (import + parse) | 45.4 ms | 4.2 MB/s |
| `.cwd` → Markdown | 266.6 ms | 0.7 MB/s |
| Markdown → HTML | 157.0 ms | 1.2 MB/s |
| Markdown → RTF | 78.2 ms | 2.4 MB/s |
| Layout / paginate (115 pages, 3,521 lines) | 961.4 ms | 120 pages/s |
| Replace all | 68.9 ms | — |
| Render page 1 → PNG (796×1125) | 1,624.8 ms | 0.6 pages/s |
| Cold start (`--version`) | 15.0 ms | — |

Baseline: `pandoc -f markdown -t html` on the same 189 KB input took 7,189.7 ms in the same session, so cwriter's Markdown → HTML path is **faster** than pandoc here (0.02× the wall time). Timings on the shared device vary with concurrent load; full numbers and the JSON line are in [benchmarks/cwriter/results.md](../../benchmarks/cwriter/results.md).

Binary size: `bin/cwriter` is a ~443 KiB release build linking the system SDL3 library.

## Feature and compatibility matrix

| Capability | Status | Notes / honest gaps |
| --- | --- | --- |
| Headings, paragraphs | ✅ | H1–H4; H4 imports map to the 17 px heading style |
| Bold, italic, underline | ✅ | per-character styles; Markdown underline uses inline `<u>` |
| Bullet / numbered lists | ✅ | continuation lines wrapped with hanging indent; nested bullets flatten to one level |
| Alignment | ✅ | left / center / right (no justified text) |
| Tables | ✅ | up to 6 columns; cell editing, wrapping, header shading, row-level page breaks; no merged cells, no insertion/deletion of rows in the GUI |
| Images | ✅ | PNG / JPEG / BMP / TGA via `stb_image`; relative paths resolve against the document folder; missing files draw a labelled placeholder; no drag-resize |
| Find & replace | ✅ | case-insensitive, whole document, replace all + next; no regex, no whole-word option |
| Undo / redo | ✅ | 200 snapshots; one step per keystroke/edit event |
| Pagination / page view | ✅ | A4-like pages with footers; page count depends on installed font metrics |
| Print preview | ✅ | 2-column grid at half scale; no actual printing (export PNG/PDF external) |
| `.cwd` native format | ✅ | lossless round trip, validated JSON parser (rejects malformed input) |
| Markdown import/export | ✅ | GFM tables, images with optional width `=N`, inline HTML for underline and centered blocks; no footnotes, task lists, nested lists or code fences (backticks are dropped) |
| HTML import/export | ✅ | semantic subset; CSS is ignored on import (only `align` / `text-align` attributes are read) |
| RTF export | ✅ | character formatting, alignment, lists, tables; images become placeholders |
| Non-ASCII text | ⚠️ gap | UTF-8 is preserved through `.cwd`/Markdown/HTML/RTF, but the page view rasterises ASCII only (other bytes render as `?`) |
| Typography | ⚠️ gap | no kerning, ligatures or right-to-left shaping; one serif family (Georgia, with DejaVu/Liberation fallback) |
| Windows build | ⚠️ gap | Windows C+ SDK exists, but SDL3 import libs and a Windows port are not provided; `build.ps1` reports this |
| True printing / PDF | ⚠️ gap | print preview + PNG export only |

## Screenshots

| Screenshot | Source |
| --- | --- |
| ![Editor window](../../docs/screenshots/cwriter/cwriter-window.png) | `cwriter samples/welcome.md --gui-shot docs/screenshots/cwriter/cwriter-window.png` (live GUI capture) |
| ![Page 1](../../docs/screenshots/cwriter/cwriter-page1.png) | `cwriter --render samples/welcome.md --png ... --page 1` |
| ![Page 2](../../docs/screenshots/cwriter/cwriter-page2.png) | `cwriter --render samples/welcome.md --png ... --page 2` |
| ![Print preview](../../docs/screenshots/cwriter/cwriter-preview.png) | `cwriter --render samples/welcome.md --png ... --preview --zoom 0.45` |

## Sample documents

* `samples/welcome.md` — 3-page handbook exercised by the tests (headings, bold/italic/underline, lists, two tables, an image, centered blocks).
* `samples/report.html` — HTML import sample (entities, inline styles, lists, table, image, alignment).
* `samples/diagram.png` — pipeline figure used by both samples (generated by `samples/make_diagram.py`).
