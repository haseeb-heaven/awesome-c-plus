# batatui — a terminal UI toolkit in C+

`batatui` is a Ratatui-style terminal UI toolkit written in C+ 0.3.3-alpha: a
double-buffered cell grid in a flat arena, an ANSI diff writer, composable
widgets, and a resource-managed terminal guard. It ships with a live dashboard
demo, a non-interactive snapshot mode for tests and CI, and a frame-rate
benchmark.

![batatui live dashboard](../../docs/screenshots/batatui/dashboard.png)

![batatui widget gallery](../../docs/screenshots/batatui/gallery.png)

## Why C+

The toolkit is mostly hot, index-heavy loops over a cell grid plus low-level
`termios`/`ioctl` calls, which is exactly C's home turf. C+ keeps that layout
and performance while adding the two things a TUI needs: deterministic RAII for
the terminal guard (`class TermGuard { … void drop(void) }`) and bounds-checked
indexing on the cell grid.

## Features

- **Double-buffered cell grid** — every frame is drawn into a flat
  `malloc`-ed arena of `Cell { codepoint, fg, bg, attrs }` with UTF-8 glyphs,
  16-colour palette, bold/dim/underline/reverse attributes and wide (CJK)
  glyph handling. Two buffers are swapped each frame.
- **ANSI diff writer** — only cells that changed since the previous frame are
  emitted, coalesced into cursor-positioned runs with minimal SGR switches.
- **Widgets** — `bt_block` (single-line border + title, returns the inner
  rect), `bt_paragraph` (word wrap), `bt_list` (selection marker, scroll
  offset and scrollbar), `bt_gauge`, `bt_sparkline` (eight block glyphs),
  `bt_table` (auto/fixed column widths, highlighted row), and `Rect` layout
  helpers `bt_split` / `bt_rect_intersect`.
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
./build.sh            # macOS / Linux  → bin/batatui + dist/batatui/batatui-macos-arm64
./run.sh              # build if needed, then launch the interactive demo
```

Windows: `powershell -File build.ps1` builds `bin/batatui.exe` with the C+
Windows SDK. Native Windows has no `termios`, so the interactive `demo`
command reports that it needs a POSIX tty; `snapshot`, `ansi` and `bench` are
portable stdio and work there.

## Usage

```sh
batatui demo [--fps N]                                # live dashboard (needs a tty)
batatui snapshot --frame 42 --width 96 --height 28    # plain-text frame (dashboard)
batatui snapshot --frame 5 --width 96 --height 28 --screen gallery
batatui ansi --frame 42 --width 96 --height 28        # ANSI frame (full coloured render)
batatui bench --frames 2000 --width 120 --height 40   # frames/sec vs full redraw
batatui --help | --version
```

`snapshot` prints exactly `height` lines, each at most `width` columns wide,
with trailing spaces trimmed. Frames are deterministic for a given
`(frame, width, height, screen)` triple, so tests can assert on them directly.

Example (`batatui snapshot --frame 12 --width 90 --height 26`):

```
┌─ batatui · live dashboard ─────────────────────────────────────────────────────────────┐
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
python3 -m unittest tests/batatui/test_batatui.py -v
```

11 end-to-end tests: geometry, widget content, determinism, live frames,
gallery, ANSI escapes, diff-vs-full size, argument validation, non-tty demo
rejection, and a real pty run of the interactive demo asserting that frames
render, `g` switches to the gallery, `q` quits, and the RAII guard restores
the cursor and leaves the alternate screen.

## Benchmark

`python3 benchmarks/batatui/bench.py --write` (2000 simulated frames per size,
C+ 0.3.3-alpha `--release`, Apple Silicon macOS):

| Terminal size | Frames | Diff writer fps | Full redraw fps | Speedup | Diff bytes/frame | Full bytes/frame | Byte ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 80x24 | 2000 | 6137.2 | 4626.7 | 1.33x | 516 | 5454 | 0.095 |
| 120x40 | 2000 | 2692.5 | 2309.6 | 1.17x | 602 | 10682 | 0.056 |
| 200x60 | 2000 | 1263.8 | 982.2 | 1.29x | 621 | 21215 | 0.029 |

The diff writer cuts terminal output by 90–97% and is ~1.2–1.3× faster than
re-emitting every cell, because most of a frame is still spent building the
widgets. Full numbers and method: `benchmarks/batatui/results.md`.

## Screenshots

- `docs/screenshots/batatui/dashboard.png` — dashboard frame 42 (`batatui ansi
  --frame 42 --width 96 --height 28` rendered through a terminal-style HTML
  capture).
- `docs/screenshots/batatui/gallery.png` — widget gallery screen showing every
  widget (`--screen gallery`).

## Layout

```
cli-devtools/batatui/
  src/batatui.cp      single-translation-unit implementation + CLI
  build.sh, build.ps1, run.sh
  README.md
tests/batatui/test_batatui.py
benchmarks/batatui/bench.py, results.md
docs/screenshots/batatui/*.png
dist/batatui/batatui-macos-arm64
```
