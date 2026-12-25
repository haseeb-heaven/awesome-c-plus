# catatui — a terminal UI toolkit in C+

`catatui` is a Ratatui/Batatui-style terminal UI toolkit written in C+
0.3.3-alpha: a double-buffered cell grid in a flat arena, a constraint layout
solver, composable widgets, an event decoder and a resource-managed terminal
guard. It ships with a live dashboard demo, a widget-gallery screen, a
non-interactive snapshot mode for tests and CI, and a frame-rate benchmark.

![catatui live dashboard](../../docs/screenshots/catatui/dashboard.png)

![catatui widget gallery](../../docs/screenshots/catatui/gallery.png)

## Why C+

The toolkit is mostly hot, index-heavy loops over a cell grid plus low-level
`termios`/`ioctl` calls, which is exactly C's home turf. C+ keeps that layout
and performance while adding the two things a TUI needs: deterministic RAII for
the terminal guard (`class TermGuard { … void drop(void) }`) and bounds-checked
indexing on the cell grid.

## Modern C+

The toolkit is written in Modern C+ (compiler default mode, no `--legacy-c`):
sources are `.cp` files that include the C+ stdlib and own all memory through
it instead of raw `malloc`/`free`.

- **`Buffer`** is a class holding a `vector<Cell, arena>` (CTL `stdlib/ctl/vector.hp`)
  with `drop()` to clear the frame; reads and writes go through the
  bounds-checked `get(x, y)` / `set(x, y, cell)` accessors.
- **`Out`** is an ANSI output builder backed by `string<arena>`
  (`stdlib/ctl/string.hp`), with `drop()`, `reset()` and `append_cp()`.
- **`Terminal`** is a non-owning session class that borrows two `Buffer`
  locals (double-buffering) plus an optional test-backend screen.
- **`TermGuard`** is an RAII class whose `drop()` restores `termios`, shows the
  cursor and leaves the alternate screen; the compiler runs it on every exit
  path.
- The double-buffered frames are `Buffer` objects swapped as pointers (no
  cell-array copies), and the bench loop drops all buffers and output objects
  explicitly.

## Features

- **Geometry and Buffer** — `Rect` with right/bottom/area/inner/union/
  intersection/centered/row/column/offset/clamp; `Buffer` cell grid with
  `init`, `clear`, `get`, `set`, `buf_fill`, `buf_paint`, `buf_clear_rect`,
  `buf_text` and alignment helpers; UTF-8 glyphs, 16-colour palette and wide
  (CJK) handling. Two buffers are swapped by pointer each frame.
- **Style / Modifier** — `Style { fg, bg, attrs }` with `style_fg`,
  `style_bg`, `style_mods`, `style_patch`; modifiers `bold`, `dim`, `italic`,
  `underlined`, `reversed` emitted as SGR `1/2/3/4/7`.
- **Layout constraint solver** — `Layout` with `Constraint`s `Length`,
  `Percentage`, `Ratio(a,b)`, `Min`, `Max`, `Fill` in a batatui/Ratatui-style
  priority solver (strong constraints first, fractional boundaries rounded at
  the end so neighbours share an edge), plus `direction`, `spacing`, margins
  and flex modes `start`, `end`, `center`, `space-between`, `space-around`,
  `space-evenly`, `legacy`.
- **Widgets** —
  - `Block`: plain / rounded / thick / double borders, per-side border mask,
    title with left/center/right alignment, inner rect.
  - `Paragraph`: word wrap, left/center/right alignment, vertical scroll.
  - `List` + `ListState`: highlight style/symbol/spacing, show-index, scroll
    offset, `select`/`next`/`previous`/`first`/`last`/`scroll`.
  - `Table` + `TableState`: header, constraint-based column widths, column
    spacing, row highlight + highlight symbol, column/cell highlight, stateful
    row selection and column selection with scroll offset.
  - `Tabs`: titles, selected tab, divider, left/right padding, highlight.
  - `Gauge`: ratio, gauge style, custom label, optional eighth-block Unicode.
  - `BarChart`: grouped bars, vertical and horizontal directions, bar width /
    gap / group gap, labels, value display, explicit maximum.
  - `Sparkline`: multi-row, eight block glyphs, optional maximum and rtl.
  - `Scrollbar` + `ScrollbarState`: vertical-left/right, horizontal-top/bottom,
    begin/end/thumb/track spans, length/position/viewport.
  - `Clear` (`clear_render`) and `Spacer` (`spacer_render`).
- **Events** — `KeyEvent` (`KeyCode` + `KeyModifiers`: shift/alt/ctrl/super),
  `MouseEventKind` (down/up/drag/moved/scroll), `Resize`, `Focus`, `Paste`,
  `Tick`; decoder handles CSI and SS3 arrows, modified arrows, Home/End,
  Insert/Delete, PageUp/PageDown, F1–F12, Shift+Tab, Alt+char, control chars,
  SGR mouse (press/release/drag/wheel), focus and bracketed paste, UTF-8
  input; leaves incomplete sequences for the next read.
- **Backends and terminal loop** — ANSI diff backend (only changed cells,
  coalesced runs, minimal SGR) and in-memory test backend; `Terminal` handles
  double buffers, resize, and full-redraw invalidation on screen switches. The
  interactive demo reacts to `↑`/`↓`/`k`/`j`, `Tab`/`g` (dashboard ↔ gallery),
  `1`/`2`, `h`/`l` (gallery tabs), mouse wheel, `p` pause, `q`/`Esc`/Ctrl-C.
- **Snapshot gallery** — `--screen gallery` renders every widget (tabs,
  paragraph, list, table, gauge, barchart, sparkline, scrollbar, all four block
  styles) into one screen.
- **CLI introspection** — `layout` runs the solver and prints the resulting
  rects; `events` decodes an escape-sequence string; `widget NAME` renders a
  single widget for tests and demos.

## Build

Requirements: the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+`.

```sh
./build.sh            # macOS / Linux  → bin/catatui + dist/catatui-macos-arm64
./run.sh              # build if needed, then launch the interactive demo
```

Windows: `powershell -File build.ps1` builds `bin/catatui.exe` with the C+
Windows SDK. Native Windows has no `termios`, so the interactive `demo`
command reports that it needs a POSIX tty; `snapshot`, `ansi`, `bench`,
`layout`, `events` and `widget` are portable stdio and work there.

## Usage

```sh
catatui demo [--fps N]                                # live dashboard (needs a tty)
catatui snapshot --frame 42 --width 96 --height 28    # plain-text frame (dashboard)
catatui snapshot --frame 5 --width 96 --height 30 --screen gallery
catatui ansi --frame 42 --width 96 --height 28        # ANSI frame (full coloured render)
catatui bench --frames 2000 --width 120 --height 40   # frames/sec vs full redraw
catatui widget table --width 40 --height 8 --frame 3  # one widget, plain text
catatui widget tabs --width 24 --height 1 --ansi      # one widget with ANSI styles
catatui layout --width 80 --height 24 --direction h \
  --spacing 1 --constraints "Length(12),Percentage(25),Ratio(1,3),Min(6),Max(14),Fill(2)"
catatui events --input $'\e[A\e[1;5C\e[<0;4;6M\t'
catatui --help | --version
```

`snapshot` prints exactly `height` lines, each at most `width` columns wide,
with trailing spaces trimmed. Frames are deterministic for a given
`(frame, width, height, screen)` triple, so tests can assert on them directly.

Example (`catatui snapshot --frame 12 --width 96 --height 28`):

```
┌ catatui · live dashboard ────────────────────────────────────────────────────────────────────┐
│┌ CPU ────────────────────────────────────────┐┌ Memory ─────────────────────────────────────┐│
││█████████████████████cpu█████████            ││█████████████████████ram█████                ││
...
```

## Fidelity mapping (Batatui / Ratatui → catatui)

The reference is the Batatui Blood port of Ratatui (`/tmp/orig/batatui`,
`src/*.blood`, `src/widgets/*.blood`). This table maps each original feature to
its C+ implementation.

| Original feature | catatui implementation |
| --- | --- |
| `Rect` geometry (`core.blood`) | `rect_make`, `rect_right/bottom/area/empty/contains/intersection/union/inner/centered/row/column/offset/clamp` |
| `Buffer` cells, `write`, `paint`, `clear`, `diff` | `Buffer` class (`vector<Cell, arena>`), `buf_fill`, `buf_paint`, `buf_clear_rect`, `buf_text`, `buf_text_align`, `ct_diff` |
| `Style` + modifiers (`BOLD`, `DIM`, `ITALIC`, `UNDERLINED`, `REVERSED`) | `Style` + `style_fg/bg/mods/patch`; SGR emission in `ct_emit_sgr` |
| `Layout` constraints `Length/Percentage/Ratio/Min/Max/Fill` | `Layout` + `Constraint` + `layout_split` (same priority solver: strongest first, shared rounded edges, Min/Fill weights) |
| `Flex` start/end/center/space-between/space-around/space-evenly/legacy | Same modes via `Layout.flex` |
| `Block` borders, title, title alignment, inner | `Block` + `block_inner` + `block_render` (plain/rounded/thick/double, side mask, title alignment) |
| `Paragraph` wrap, alignment, scroll_y | `Paragraph` + `paragraph_render` (`wrap`, `alignment`, `scroll`) |
| `List`/`Selection` highlight symbol, spacing, scroll offset | `ListWidget` + `ListState` (`select/next/previous/first/last/scroll`), `highlight_symbol`, `highlight_spacing`, `show_index` |
| `Table`/`Selection` header, constraint widths, row/column highlight | `TableWidget` + `TableState` (`selected/offset/column`), constraint widths via `layout_split`, highlight symbol, row/column/cell styles |
| `Tabs` | `Tabs` + `tabs_render` (titles, selected, divider, left/right, highlight) |
| `Gauge` and `LineGauge` shapes | `Gauge` + `gauge_render` (ratio, gauge style, label, Unicode eighth blocks) |
| `BarChart` grouped vertical/horizontal | `BarChart` + `BarGroup` + `Bar`, `barchart_render` (vertical/horizontal, labels, value text, gaps, maximum) |
| `Sparkline` good/bad/absent symbols | `Sparkline` + `sparkline_render` (multi-row block glyphs, maximum, rtl) |
| `Scrollbar` + `ScrollbarState` | `Scrollbar` + `ScrollbarState` (`length/position/viewport`), four orientations, span fields |
| `Clear` widget | `clear_render` |
| Spacer / layout spacer | `spacer_render` and `Layout` spacing/flex |
| `Event` decoding (`event.blood`) | `Event`/`KeyEvent`/`MouseEvent`/`KeyCode`/`KeyModifiers` + `event_decode` (CSI/SS3/SGR mouse/paste/focus/UTF-8) |
| `Backend` trait + `AnsiBackend` + `TestBackend` | `ansi_backend_present` (diff writer) and `test_backend_present` (screen copy) dispatched by `Terminal.backend` |
| `Terminal` frame/flush/resize | `Terminal` class (`init/resize/frame/present/invalidate`) |
| `run_app` event loop | `ct_interactive` loop + `demo_handle_event` |
| Widget examples + gallery | `--screen gallery`; per-widget `catatui widget NAME` demos |

### Not covered (honest gaps)

- **Styled runs / `Span` / `Line` / `Text`**: paragraph and table cells are
  plain UTF-8 strings with one style per widget; there is no per-span styled
  text or multi-style line composition.
- **Charts**: `Chart` (line/bar/scatter with axes and legends) is not
  implemented — `BarChart` and `Sparkline` are.
- **Canvas / painter**, `Calendar`, `Shadow`, `Fill`, mascot/logo examples, and
  `Monthly` are not implemented.
- **Block extras**: custom `BorderSet`, merge strategies (junction glyph
  merging), multiple titles, bottom titles, a separate `Padding` type (padding
  fields exist on `Block`), and the remaining exotic `BorderType` variants
  beyond plain/rounded/thick/double.
- **List/Table extras**: variable-height (multi-line) rows, `bottom_to_top`,
  repeated highlight symbols, table footer, cell `span` (colspan), `Flex`
  table column flex (table uses start flex).
- **Gauge**: colour inversion follows Ratatui's label trick, but there is no
  `LineGauge`.
- **Colours**: 16-colour ANSI only; no indexed-256 or RGB colour/style remove
  masks yet (the `Style` struct has no `remove` field).
- **Terminal/backend**: no inline or fixed viewport modes, no hyperlink (OSC 8)
  cells, no mouse/paste/focus terminal enable/disable sequences, no linked
  scrollback test backend, no async I/O or scheduler; the event loop polls
  input with `select` at the frame rate.
- **Events**: Kitty keyboard protocol is limited to a basic `CSI u`
  codepoint parse; F13+ and some vendor sequences are ignored; legacy X10 mouse
  is not decoded.
- **Layout limits**: a layout holds at most 16 constraints, a table at most 8
  explicit column constraints, and a bar chart at most 4 groups (stack arrays;
  no heap allocation per widget).
- **`split_with_spacers`** is not exposed as its own function; spacing/flex
  inside `layout_split` covers the layout cases.

## Tests

```sh
python3 -m unittest tests/catatui/test_catatui.py -v
```

32 end-to-end tests: dashboard/gallery snapshot geometry and widget content,
determinism and live frames, ANSI escapes, diff-vs-full size, argument
validation, non-tty demo rejection; layout solver cases (Fill rounding,
Length/Max/Fill, Percentage/Ratio/Min/Max/Length/Fill, spacing, margins, flex
start/end/center/space-around/legacy, validation); event decoding (CSI/SS3
arrows, modifiers, function keys, control chars, UTF-8, SGR mouse, focus,
paste, incomplete sequences); block border styles + title alignment; paragraph
wrap and all three alignments; list stateful selection/scroll; table
constraints + selection; tabs highlight; gauge ratios; bar chart groups;
sparkline glyphs; scrollbar thumb movement; clear and spacer; widget
validation; and real pty runs of the interactive demo (`↑/↓`, `g`, `Tab`,
Ctrl-C, `q` quit, RAII guard restoring cursor + alternate screen).

## Benchmark

`python3 benchmarks/catatui/bench.py --write` (2000 simulated frames per size,
C+ 0.3.3-alpha `--release`, Apple Silicon macOS):

| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 2000 | 4079.3 | 3061.6 | 1.33x | 555 | 5438 | 0.102 |
| 120x40 | 2000 | 1537.6 | 878.1 | 1.75x | 678 | 10748 | 0.063 |
| 200x60 | 2000 | 415.6 | 356.0 | 1.17x | 748 | 21284 | 0.035 |

The diff writer cuts terminal output by 90–97% and is 1.17–1.75× faster than
re-emitting every cell, because most of a frame is still spent building the
widgets. Full numbers and method: `benchmarks/catatui/results.md`.

## Screenshots

- `docs/screenshots/catatui/dashboard.png` — dashboard frame 42 (`catatui ansi
  --frame 42 --width 96 --height 28` rendered through a terminal-style HTML
  capture).
- `docs/screenshots/catatui/gallery.png` — full widget gallery screen
  (`catatui ansi --frame 2 --width 96 --height 30 --screen gallery`).

## Layout

```
apps/catatui/
  src/catatui.cp      single-translation-unit implementation + CLI
  build.sh, build.ps1, run.sh
  README.md
tests/catatui/test_catatui.py
benchmarks/catatui/bench.py, results.md
docs/screenshots/catatui/*.png
dist/catatui-macos-arm64
```
