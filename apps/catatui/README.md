# catatui — a Ratatui-equivalent terminal UI toolkit in Modern C+

`catatui` is a full Ratatui-style toolkit written in **Modern C+** (compiler
default safe mode, no `--legacy-c`): a double-buffered cell grid, 16/256/RGB
colours and modifiers, a rich `Span → Line → Text` model, a constraint layout
solver with flex modes, an ANSI diff backend, an RAII terminal guard (alternate
screen, cursor, inline viewport), a key/mouse/paste event decoder, and the
complete widget set — Block, Paragraph, List, Table, Tabs, Gauge, LineGauge,
BarChart, Sparkline, Chart (braille), Canvas (braille shapes), Scrollbar,
Calendar, Tree, Throbber, Input, Clear and Spacer — each with state where
Ratatui has stateful widgets.

It ships **14 interactive demo screens** (dashboard, widget gallery, colours &
styles, layout constraints, bar chart, sparkline, table, list, tabs, gauge,
calendar, canvas/braille, chart, inline viewport), **headless frame snapshots**
for tests and CI, a terminal screenshot gallery, 60 end-to-end tests and a
frame-rate benchmark.

![catatui live dashboard](../../docs/screenshots/catatui/dashboard.png)

## Why C+

The toolkit is mostly hot index-heavy loops over a cell grid plus low-level
`termios`/`ioctl` calls — C's home turf. C+ keeps that layout and performance
while adding what a TUI needs: deterministic RAII for the terminal guard
(`class TermGuard { … void drop(void) }`), bounds-checked `vector<Cell, arena>`
storage, and zero-overhead release builds.

## Modern C+

All sources are `.cp` in the compiler's default safe mode:

- **`Buffer`** is a class owning a `vector<Cell, arena>` (CTL) with `drop()`;
  reads and writes go through bounds-checked `get(x, y)` / `set(x, y, cell)`.
- **`Out`** is an ANSI output builder backed by `string<arena>`.
- **`Terminal`** borrows two `Buffer` frames (double buffering), handles resize,
  offsets (inline viewport), cursor show/hide/move, clear and alternate screen.
- **`TermGuard`** is an RAII class whose `drop()` restores `termios`, the
  cursor, and the alternate screen (or the inline viewport) on every exit path.
- Widgets are plain value structs; stateful widgets take an explicit state
  pointer (`ListState`, `TableState`, `ScrollbarState`), mirroring Ratatui's
  `StatefulWidget`.

## Feature parity matrix vs Ratatui

Legend: ✅ matches Ratatui's surface · ◐ matches with listed caveat · ❌ not
implemented (reason given).

### Core: buffer, style, colours, text

| Ratatui API | catatui | Status | Notes |
| --- | --- | --- | --- |
| `Rect` (`x, y, width, height`, `inner`, `union`, `intersection`, `centered`, rows/cols) | `Rect`, `rect_*` helpers | ✅ | row/column/offset/clamp/contains included |
| `Buffer` (`Cell` grid, `set_string`, `set_style`, `clear`, `diff`) | `Buffer`, `buf_put`, `buf_text`, `buf_text_align`, `buf_fill`, `buf_paint`, `buf_clear_rect`, `ct_diff` | ✅ | wide-glyph continuation cells, UTF-8 |
| Unicode display width | `ct_cp_width` | ◐ | CJK and emoji ranges are width 2; zero-width combining marks are not modelled |
| `Cell` (`symbol`, `fg`, `bg`, `modifier`, skip) | `Cell { cp, style }` | ✅ | |
| `Style` fg/bg, `patch`, `fg/bg/modifier/add_modifier/remove_modifier` | `Style`, `style_fg/bg/mods/patch`, `style_set_fg/bg`, `style_add_mod/remove_mod` | ✅ | |
| `Color`: Reset, named 16 colours, `Indexed(u8)` (256), `Rgb(r,g,b)` | `color_default`, `color_index(0..255)`, `color_rgb`, `color_<name>` | ✅ | SGR 30-37/90-97, `38;5;n`, `38;2;r;g;b` (same for bg) |
| `Modifier`: BOLD, DIM, ITALIC, UNDERLINED, SLOW_BLINK, RAPID_BLINK, REVERSED, HIDDEN, CROSSED_OUT | `ATTR_*` | ✅ | emitted as SGR 1..9 |
| `Line`, `Span`, `Text` with per-span styles, alignment, wrapping | `TextSpan` (`span_text`/`span_styled`/`span_raw`), `TextLine`, `Text`, `text_init/push/line_push`, `paragraph_rich`, `text_render` | ✅ | word wrap across spans, left/center/right alignment, scroll |
| `Stylize` trait (`"x".bold().red()`) | `style_mods`, `style_fg_c`, `style_bg_c`, `style_add_mod` | ◐ | C+ has no extension methods; style builders are free functions |

### Layout

| Ratatui API | catatui | Status | Notes |
| --- | --- | --- | --- |
| `Layout`, `direction`, `constraints`, `spacing`, `margin`, `flex` | `Layout`, `layout_new`, `layout_add`, `layout_split` | ✅ | |
| Constraints `Length`, `Percentage`, `Ratio`, `Min`, `Max`, `Fill(weight)` | `c_length`, `c_percentage`, `c_ratio`, `c_min`, `c_max`, `c_fill` | ✅ | same priority solver: strongest first, fractional boundaries rounded once so neighbours share edges |
| `Flex` Start/End/Center/SpaceBetween/SpaceAround/SpaceEvenly/Legacy | `FLEX_*` | ✅ | all seven modes |
| `Layout::split` + spacer rects | `layout_split` | ◐ | rects only; spacers are implicit in `spacing`/flex (no `split_with_spacers`) |
| 16-constraint cap | `CT_MAX_CONSTRAINTS` | ◐ | fixed stack array; increase the constant to raise the cap |

### Terminal, backend, events

| Ratatui API | catatui | Status | Notes |
| --- | --- | --- | --- |
| `Terminal` init/restore, `draw`, `resize`, `clear`, cursor show/hide | `Terminal`, `TermGuard` (RAII), `cursor_to`, `show_cursor`, `hide_cursor`, `clear`, `enter_alternate`, `leave_alternate` | ✅ | |
| Alternate screen / raw mode | `TermGuard.enter()` / `drop()` | ✅ | restores `termios`, cursor and alt screen |
| Inline / fixed viewport | `TermGuard.enter_inline()`, `Terminal.set_viewport(x, y)`, `demo --inline` | ✅ | renders into the bottom 10 rows without touching scrollback |
| Diff backend + test backend | `ansi_backend_present`, `ct_diff`, `test_backend_present` | ✅ | coalesced runs, minimal SGR; full-redraw fallback on invalidate |
| Backend trait / generic `Backend` | `Terminal.backend` (ANSI, TEST) | ◐ | static dispatch instead of a trait object |
| `KeyEvent` (char + named keys + modifiers), `KeyCode` | `KeyEvent`, `KEY_*`, `KEY_MOD_*` | ✅ | CSI/SS3 arrows, Home/End, Ins/Del, PgUp/PgDn, F1–F12, Tab/BackTab, Ctrl/Alt/Super, UTF-8, `CSI u` |
| `MouseEvent` (down/up/drag/moved/scroll_*, buttons, modifiers) | `MouseEvent`, `MOUSE_*` | ✅ | SGR mouse (`CSI < b;x;y M/m`) |
| `Event::Paste`, `FocusGained/Lost`, `Resize`, `Tick` | `EVENT_PASTE`, `EVENT_FOCUS`, `EVENT_RESIZE`, `EVENT_TICK` | ✅ | bracketed paste, focus in/out, resize from `ioctl` polling, tick by frame loop |
| Event polling | decoder + `select()` loop in `ct_interactive` | ◐ | synchronous polling (no async `crossterm` event stream/crossterm poll timeout API) |
| Kitty keyboard protocol | `CSI u` codepoint + modifiers | ◐ | basic parse only; no full Kitty progressive-enhancement flags |
| Terminal enable/disable for mouse/paste/focus | not emitted by default | ❌ | the demos work with keyboard; mouse/paste sequences are decoded but the terminal modes are not toggled |

### Widgets

| Ratatui widget | catatui | State | Status | Notes |
| --- | --- | --- | --- | --- |
| `Block` | `Block`, `block_make`, `block_inner`, `block_render` | — | ✅ | plain/rounded/thick/double borders, per-side mask, title + alignment, padding |
| `Paragraph` | `Paragraph`, `paragraph_make`, `paragraph_rich`, `paragraph_render` | scroll | ✅ | plain + rich text, word wrap, left/center/right |
| `List` | `ListWidget` + `ListState` | ✅ | ✅ | highlight symbol/style/spacing, show_index, select/next/prev/first/last/scroll, auto-scroll |
| `Table` | `TableWidget` + `TableState` | ✅ | ✅ | headers, constraint columns, column spacing, row highlight, column/cell highlight, selection + scroll |
| `Tabs` | `Tabs` | selected idx | ✅ | titles, divider, left/right padding, highlight |
| `Gauge` | `Gauge` | ratio | ✅ | label, gauge style, label style, optional 1/8 block Unicode |
| `LineGauge` | `LineGauge`, `linegauge_init`, `linegauge_render` | ratio | ✅ | `├ ━ ─ ┤` line with centered label |
| `BarChart` | `BarChart`, `BarGroup`, `Bar` | — | ✅ | grouped, vertical + horizontal, labels, values, gaps, maximum |
| `Sparkline` | `Sparkline` | — | ✅ | multi-row, 8 block glyphs, maximum, rtl |
| `Chart` | `Chart`, `ChartDataset`, `chart_init/add_dataset/add_x_tick/add_y_tick`, `chart_render` | — | ✅ | braille plot, line/scatter/bar datasets, axes, ticks, legend, multiple colours |
| `Canvas` | `CanvasWidget` (`canvas_init/add_point/add_line/add_rect/add_circle`, `canvas_render`) | — | ✅ | 2×4 braille grid, data-space mapping, filled/outline rect + circle |
| `Scrollbar` | `Scrollbar` + `ScrollbarState` | ✅ | ✅ | vertical-left/right, horizontal-top/bottom, begin/end/thumb/track spans |
| `Calendar` | `Calendar`, `calendar_init`, `calendar_render` | selected day | ✅ | month grid, Monday-first, highlighted day, event-day style |
| `Clear` | `clear_render` | — | ✅ | |
| `Tree` | `Tree`, `TreeItem`, `tree_init`, `tree_render` + `ListState` | ✅ | ✅ | depth-first flattening, expand/collapse, connectors, highlight + scroll |
| Throbber (spinner) | `Throbber`, `throbber_init`, `throbber_render` | frame | ✅ | braille + dot frame sets |
| `TextEdit`-like input | `InputState`, `input_init`, `input_handle_key`, `input_render` | ✅ | ✅ | insert/backspace/delete, arrows, Home/End, word motions, Ctrl-A/E/U/K/W, horizontal scroll, reversed cursor |
| Spacer | `spacer_render`, layout spacing | — | ✅ | |
| `WidgetRef` / `StatefulWidget` traits | free `*_render` functions | — | ◐ | C+ has no traits; state is passed explicitly |
| `Block` multi-title / bottom titles / custom `BorderSet` | single title, 4 border sets | — | ❌ | kept the common 90% case; adding title arrays is straightforward |
| `Table` footer, colspan, multi-line rows | not implemented | — | ❌ | table rows are one line high by design |
| `List` multi-line items, scrollbar integration | not implemented | — | ❌ | use a separate Scrollbar widget |
| `Chart` y-axis title, line breaks, `LegendPosition` | legend top-left, x title only | — | ◐ | y tick labels are rendered; y title field exists but is not drawn |
| `Sparkline` absent/bad symbols | single style | — | ◐ | pass a different `Style` for the whole sparkline |
| `BarChart` `Bar::text_value`, stacked bars | value text via `Bar.display` | — | ◐ | stacked groups not implemented |
| `Canvas` `Line`, `Rectangle`, `Circle`, `Points` painter | same four shapes | — | ✅ | no `Label`/map resolutions (world map) |
| `Calendar` multi-month / `Monthly` | single month | — | ❌ | demos render one month |
| `Ratatui` layout cache / `Frame` API | direct `Buffer` rendering | — | ◐ | no retained-mode `Frame<'_>` abstraction |

## Screenshot gallery

Every demo renders deterministically headless through `catatui render-frame
--ansi`, and the screenshot renderer parses that escape stream (SGR 16/256/RGB,
cursor positioning) into a PNG terminal window.

| Demo | Screenshot |
| --- | --- |
| **dashboard** — CPU/Memory gauges, sparklines, processes table, event list | ![dashboard](../../docs/screenshots/catatui/dashboard.png) |
| **gallery** — every original widget on one screen | ![widget gallery](../../docs/screenshots/catatui/gallery.png) |
| **colours** — ANSI 16, 256-colour cube, 24-bit RGB gradients, modifiers, rich text | ![colours](../../docs/screenshots/catatui/colours.png) |
| **layout** — Length/Min/Max/Ratio/Percentage/Fill, spacing and all flex modes | ![layout](../../docs/screenshots/catatui/layout.png) |
| **barchart** — grouped vertical bars + horizontal bars | ![bar chart](../../docs/screenshots/catatui/barchart.png) |
| **sparkline** — three animated multi-row sparklines (one rtl) | ![sparkline](../../docs/screenshots/catatui/sparkline.png) |
| **table** — 6 columns, constraint widths, row + column selection | ![table](../../docs/screenshots/catatui/table.png) |
| **list** — selectable indexed list, details pane, input field | ![list](../../docs/screenshots/catatui/list.png) |
| **tabs** — 5 tabs with per-tab bodies (gauge, logs, tree, text) | ![tabs](../../docs/screenshots/catatui/tabs.png) |
| **gauge** — block gauge, Unicode 1/8 gauge, line gauges, throbber | ![gauge](../../docs/screenshots/catatui/gauge.png) |
| **calendar** — December 2026 with selected day and event days | ![calendar](../../docs/screenshots/catatui/calendar.png) |
| **canvas** — braille circle, lines, rectangle and orbiting points | ![canvas](../../docs/screenshots/catatui/canvas.png) |
| **chart** — braille line + scatter plot with axes, ticks and legend | ![chart](../../docs/screenshots/catatui/chart.png) |
| **inline** — inline viewport rendering below terminal scrollback | ![inline viewport](../../docs/screenshots/catatui/inline.png) |

Regenerate all screenshots:

```sh
PYTHONPATH=~/.capy/work/pylibs python3 apps/catatui/tools/render_png.py
```

## Demos and CLI

```sh
catatui demo [--fps N] [--demo NAME] [--inline]   # interactive (needs a tty)
catatui demos                                     # list the 14 demo names
catatui render-frame --demo NAME --frame N --width W --height H [--ansi]
catatui snapshot --screen NAME --width W --height H
catatui ansi --screen NAME --width W --height H
catatui bench --frames N --width W --height H
catatui widget NAME --width W --height H [--frame N] [--ansi]
catatui layout --width W --height H --constraints "Length(4),Fill(1)" \
               [--direction h|v] [--spacing N] [--flex NAME] [--margin H,V]
catatui events --input STRING
```

Demo names: `dashboard`, `gallery`, `colours`, `layout`, `barchart`,
`sparkline`, `table`, `list`, `tabs`, `gauge`, `calendar`, `canvas`, `chart`,
`inline`.

Widget names: `block`, `paragraph`, `list`, `table`, `tabs`, `gauge`,
`barchart`, `sparkline`, `scrollbar`, `clear`, `spacer`, `text`, `colors`,
`canvas`, `chart`, `calendar`, `throbber`, `linegauge`, `tree`, `input`.

Interactive keys: `Tab`/`Shift-Tab` cycle demos, `1`–`9` jump to a demo,
`↑`/`↓`/`j`/`k` move the selection, `←`/`→`/`h`/`l` move tabs/columns (or the
day in calendar), `g` toggles dashboard ↔ gallery, mouse wheel scrolls, `p`
pauses, `q`/`Esc`/Ctrl-C quits. In the `list` demo the input field consumes
text keys (`←`/`→`, Home/End, Backspace/Delete, Ctrl-A/E/U/K/W).

`catatui demo --inline` renders a 10-row live viewport at the bottom of the
terminal without entering the alternate screen. `--fps` throttles the frame
loop. Snapshot frames are deterministic for a given `(demo, frame, width,
height)`.

## Usage examples (C+)

Set up a buffer, paint a styled block and aligned rich text:

```c++
Buffer buf = Buffer();
buf.init(80, 24);
Rect full = rect_make(0, 0, buf.width(), buf.height());
Block blk = block_make(" status ", style_fg_c(color_rgb(255, 170, 60)));
blk.border_type = BORDER_ROUNDED;
blk.title_alignment = ALIGN_CENTER;
Rect inner = block_render(&buf, full, &blk);

Text t;
text_init(&t);
text_line_init(&t.lines[t.count++], ALIGN_CENTER);
text_line_push(&t.lines[0], "catatui ", style_make(CT_WHITE, CT_DEFAULT, ATTR_BOLD));
text_line_push(&t.lines[0], "ready", style_fg_c(color_index(196)));
Paragraph p = paragraph_rich(&t, 1);
paragraph_render(&buf, inner, &p);
```

Solve a layout and render widgets into the resulting rects:

```c++
Layout row = layout_new(DIR_HORIZONTAL);
row.spacing = 1;
layout_add(&row, c_percentage(25));
layout_add(&row, c_fill(1));
layout_add(&row, c_length(20));
Rect cols[3];
layout_split(&row, inner, cols, 3);
```

Stateful list and table:

```c++
ListState ls;
list_state_init(&ls);
ls.selected = 2;
ListWidget lw;
list_widget_init(&lw);
lw.items = items; lw.count = 20;
lw.highlight_style = style_make(CT_WHITE, CT_BLUE, ATTR_BOLD);
list_render(&buf, cols[0], &lw, &ls);

TableState ts;
table_state_init(&ts);
ts.selected = 3;
TableWidget tw;
table_widget_init(&tw);
tw.headers = headers; tw.ncols = 4;
tw.cells = cells; tw.nrows = 12;
tw.widths[0] = c_length(6); tw.widths[1] = c_fill(1); tw.nwidths = 2;
table_render(&buf, cols[1], &tw, &ts);
```

Braille chart:

```c++
double xs[24], ys[24];       // fill with samples
Chart c;
chart_init(&c, 0.0, 23.0, 0.0, 100.0);
chart_add_dataset(&c, xs, ys, 24, "load", color_rgb(255, 170, 60), CHART_LINE);
chart_add_x_tick(&c, 0.0, "0");
chart_add_y_tick(&c, 50.0, "50");
chart_render(&buf, area, &c);
```

ANSI diff output and an RAII terminal:

```c++
TermGuard guard = TermGuard();
if (guard.enter() != 0) return 2;
Terminal term = Terminal();
term.init(&buf_a, &buf_b, &screen, w, h, BACKEND_ANSI);
Buffer *frame = term.frame();
ct_render(frame, tick, &state);
Out out = Out();
term.present(&out);          // writes only changed cells
write(STDOUT_FILENO, out.cstr(), out.size());
```

## Build and run

Requirements: C+ compiler `c+` 0.4.0-alpha on `PATH` or at
`~/.capy/work/cplus-sdk-0.4.0/bin/c+`.

```sh
./build.sh            # macOS / Linux → bin/catatui + dist/catatui-macos-arm64
./run.sh              # build if needed, then interactive dashboard
catatui render-frame --demo colours --width 100 --height 30 --ansi
```

Windows: `powershell -File build.ps1` builds `bin/catatui.exe` with the C+
Windows SDK. Native Windows has no `termios`, so interactive `demo` reports
that it needs a POSIX tty; `render-frame`, `snapshot`, `ansi`, `bench`,
`layout`, `events` and `widget` are portable stdio and work there.

## Tests

```sh
python3 -m unittest tests/catatui/test_catatui.py -v
```

60 end-to-end tests cover:

- snapshot geometry/determinism and every one of the 14 demos via
  `render-frame`;
- every widget snapshot (block, paragraph, list, table, tabs, gauge, barchart,
  sparkline, scrollbar, clear/spacer, text, colors, canvas, chart, calendar,
  throbber, linegauge, tree, input);
- layout solver: Fill rounding/overlap, all constraint kinds and weights,
  spacing, margins, flex start/end/center/space-around/space-between, legacy
  expansion and validation;
- events: CSI/SS3 keys, modifiers, F1–F12, Tab/BackTab, UTF-8, Alt/Ctrl,
  SGR mouse down/up/drag/scroll/buttons, focus, bracketed paste, incomplete
  sequences;
- ANSI emission: cursor positioning, 16/256/RGB SGR, modifiers, diff smaller
  than full redraw, 256/RGB codes for the colours demo and colours widget;
- real pty runs: dashboard/gallery, Tab cycling, `g` toggle, list-demo input
  editing, Tab-switch to Metrics, inline viewport (no alternate screen), and
  RAII restore of cursor + alternate screen.

## Benchmark

`python3 benchmarks/catatui/bench.py --write` — 2000 simulated dashboard frames
per size, C+ 0.4.0-alpha `--release`, Apple Silicon macOS (measured Dec 26 2026
while the machine was shared by parallel builds):

| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 2000 | 1366.4 | 1158.4 | 1.18x | 555 | 5438 | 0.102 |
| 120x40 | 2000 | 555.7 | 451.2 | 1.23x | 678 | 10748 | 0.063 |
| 200x60 | 2000 | 227.1 | 141.0 | 1.61x | 748 | 21284 | 0.035 |

The diff writer emits 90–97% fewer bytes than a full redraw and is 1.18–1.61×
faster, because most of each frame is spent rebuilding widgets. Full numbers
and method: `benchmarks/catatui/results.md`.

## Layout

```
apps/catatui/
  src/catatui.cp             single-translation-unit toolkit + demos + CLI
  tools/render_png.py        ANSI frame → PNG terminal screenshot renderer
  build.sh, build.ps1, run.sh
  README.md
tests/catatui/test_catatui.py
benchmarks/catatui/bench.py, results.md
docs/screenshots/catatui/*.png   (14 demo screenshots)
dist/catatui-macos-arm64
```
