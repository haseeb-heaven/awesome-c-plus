# catatui — a terminal UI toolkit in C+

`catatui` is a Ratatui-style terminal UI toolkit written in C+ 0.3.3-alpha: a
double-buffered cell grid in a flat arena, an ANSI diff writer, composable
widgets, and a resource-managed terminal guard. It ships with a live dashboard
demo, a non-interactive snapshot mode for tests and CI, and a frame-rate
benchmark.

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
  bounds-checked `get(x, y)` / `set(x, y, cell)` accessors, not raw cell
  pointer arithmetic.
- **`Out`** is an ANSI output builder backed by `string<arena>`
  (`stdlib/ctl/string.hp`), with `drop()`, `reset()` and `append_cp()`.
- **`ct_table`** computes its column widths in a `vector<int, arena>`.
- **`TermGuard`** is an RAII class whose `drop()` restores `termios`, shows the
  cursor and leaves the alternate screen; the compiler runs it on every exit
  path.
- The double-buffered frames are `Buffer` objects swapped as pointers (no
  cell-array copies), and the bench loop drops all buffers and output objects
  explicitly.

## Features

- **Double-buffered cell grid** — every frame is drawn into an arena-backed
  vector of `Cell { codepoint, fg, bg, attrs }` with UTF-8 glyphs, 16-colour
  palette, bold/dim/underline/reverse attributes and wide (CJK) glyph
  handling. Two buffers are swapped by pointer each frame.
- **ANSI diff writer** — only cells that changed since the previous frame are
  emitted, coalesced into cursor-positioned runs with minimal SGR switches.
- **Widgets** — `ct_block` (single-line border + title, returns the inner
  rect), `ct_paragraph` (word wrap), `ct_list` (selection marker, scroll
  offset and scrollbar), `ct_gauge`, `ct_sparkline` (eight block glyphs),
  `ct_table` (auto/fixed column widths, highlighted row), and `Rect` layout
  helpers `ct_split` / `ct_rect_intersect`.
- **RAII terminal guard** — enters raw mode + alternate screen; `drop()`
  always restores `termios`, shows the cursor and leaves the alternate screen
  on normal exit, errors and `SIGINT`/`SIGTERM`/`SIGHUP`.
- **Demo app** — interactive live dashboard: gauges, sparklines, process
  table and events list. Keys: `↑`/`↓` or `k`/`j` select, `g` toggles the
  widget gallery, `p` pauses, `q` (or `Ctrl-C`) quits.
- **Snapshot mode** — deterministic plain-text (or ANSI) dump of any frame
  for tests and for terminal capture.

## Build

Requirements: the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+`.

```sh
./build.sh            # macOS / Linux  → bin/catatui + dist/catatui/catatui-macos-arm64
./run.sh              # build if needed, then launch the interactive demo
```

Windows: `powershell -File build.ps1` builds `bin/catatui.exe` with the C+
Windows SDK. Native Windows has no `termios`, so the interactive `demo`
command reports that it needs a POSIX tty; `snapshot`, `ansi` and `bench` are
portable stdio and work there.

## Usage

```sh
catatui demo [--fps N]                                # live dashboard (needs a tty)
catatui snapshot --frame 42 --width 96 --height 28    # plain-text frame (dashboard)
catatui snapshot --frame 5 --width 96 --height 28 --screen gallery
catatui ansi --frame 42 --width 96 --height 28        # ANSI frame (full coloured render)
catatui bench --frames 2000 --width 120 --height 40   # frames/sec vs full redraw
catatui --help | --version
```

`snapshot` prints exactly `height` lines, each at most `width` columns wide,
with trailing spaces trimmed. Frames are deterministic for a given
`(frame, width, height, screen)` triple, so tests can assert on them directly.

Example (`catatui snapshot --frame 12 --width 90 --height 26`):

```
┌─ catatui · live dashboard ─────────────────────────────────────────────────────────────┐
│┌─ CPU ────────────────────────────────────┐┌─ Memory ─────────────────────────────────┐│
││cpu                                    74%││ram                                    64%││
││[██████████████████████████████░░░░░░░░░░]││[█████████████████████████░░░░░░░░░░░░░░░]││
││                                          ││                                          ││
││▄▅▆▇▅▆▆▇▇▇██▅▅▅▄▄▄▄▄▁▁▁▁▂▂▃▄▂▃▃▄▅▆▇▇█▆▆▇▇▇││▄▄▄▄▄▄▁▁▂▂▃▃▄▅▂▃▄▅▆▆▇▇█▅▅▆▆▆▆▆▆▃▃▃▃▃▃▃▄▁▂▂││
│└──────────────────────────────────────────┘└──────────────────────────────────────────┘│
│┌─ Processes ────────────────────────────────────────┐┌─ Events ───────────────────────┐│
││PID   NAME          USER    CPU%                    ││  tick: frame rendered via ANSI ││
…
```

## Tests

```sh
python3 -m unittest tests/catatui/test_catatui.py -v
```

11 end-to-end tests: geometry, widget content, determinism, live frames,
gallery, ANSI escapes, diff-vs-full size, argument validation, non-tty demo
rejection, and a real pty run of the interactive demo asserting that frames
render, `g` switches to the gallery, `q` quits, and the RAII guard restores
the cursor and leaves the alternate screen.

## Benchmark

`python3 benchmarks/catatui/bench.py --write` (2000 simulated frames per size,
C+ 0.3.3-alpha `--release`, Apple Silicon macOS):

| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 2000 | 2120.0 | 1702.8 | 1.25x | 516 | 5454 | 0.095 |
| 120x40 | 2000 | 1091.5 | 740.0 | 1.48x | 602 | 10682 | 0.056 |
| 200x60 | 2000 | 445.7 | 311.7 | 1.43x | 621 | 21215 | 0.029 |

The diff writer cuts terminal output by 90–97% and is ~1.2–1.5× faster than
re-emitting every cell, because most of a frame is still spent building the
widgets. These numbers are from the arena-vector build (bounds-checked cell
access is somewhat slower than the old raw-array indexing; the diff writer
still runs above 2000 fps at 80x24). Full numbers and method:
`benchmarks/catatui/results.md`.

## Screenshots

- `docs/screenshots/catatui/dashboard.png` — dashboard frame 42 (`catatui ansi
  --frame 42 --width 96 --height 28` rendered through a terminal-style HTML
  capture).
- `docs/screenshots/catatui/gallery.png` — widget gallery screen showing every
  widget (`--screen gallery`).

## Layout

```
cli-devtools/catatui/
  src/catatui.cp      single-translation-unit implementation + CLI
  build.sh, build.ps1, run.sh
  README.md
tests/catatui/test_catatui.py
benchmarks/catatui/bench.py, results.md
docs/screenshots/catatui/*.png
dist/catatui/catatui-macos-arm64
```
