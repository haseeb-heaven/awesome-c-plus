# cinkscape — vector graphics editor & SVG rasteriser in Modern C+

A native vector editor: it parses and renders SVG (paths, fills, strokes,
transforms, text), lets you draw and edit shapes with a mouse, edit Bezier
nodes and handles, snap to a grid and to other shapes, manage a layer stack,
undo/redo, save SVG and export a PNG — plus a headless CLI that rasterises and
edits SVG files without opening a window.

Everything is written in **C+ 0.3.3-alpha** (checked/safe mode, `.cp` + `.hp`,
no `--legacy-c`) and ships as one 220 KB standalone binary.

![cinkscape editing the logo sample](../../docs/screenshots/cinkscape/cinkscape-editor.png)

| Node tool with a Bezier node selected | Bezier pen mid-drawing |
| --- | --- |
| ![node editing](../../docs/screenshots/cinkscape/cinkscape-node-edit.png) | ![bezier pen](../../docs/screenshots/cinkscape/cinkscape-bezier-pen.png) |

## What it does

**SVG reader & writer**
- `<rect>` (with `rx`/`ry` rounded corners), `<circle>`, `<ellipse>`, `<line>`,
  `<polyline>`, `<polygon>`, `<path>`, `<text>` and nested `<g>` groups.
- Full path data: `M/m L/l H/h V/v C/c S/s Q/q T/t A/a Z/z`, relative forms,
  repeated coordinates and arcs (endpoint → centre → cubic conversion).
- Paint: `fill`, `stroke`, `stroke-width`, `opacity`, `fill-opacity`,
  `stroke-opacity`; `#rgb`, `#rrggbb`, `rgb()`, named colours, `none`; inline
  `style="..."`; inheritable presentation attributes on groups.
- Transforms: `matrix`, `translate`, `scale`, `rotate` (with centre),
  `skewX`, `skewY`, composed through nested groups.
- Entities (`&amp; &lt; &gt; &quot; &apos; &#NNN;`), comments, CDATA, XML
  declarations; unknown elements and `<defs>/<style>/<script>` blocks skipped.
- Normalised output with `id`, geometry, style and a `matrix(...)` transform.

**Software rasteriser (no external graphics library)**
- Nonzero-winding scanline fill, anti-aliased through 2×2 supersampling
  (configurable 1–4).
- Strokes with configurable width, round joins and round caps.
- 5×7 bitmap text at any size with `text-anchor` start/middle/end and rotated
  glyph quads through the shape transform.
- Straight-alpha compositing (`opacity`, `fill-opacity`, `stroke-opacity`,
  transparent or solid background).
- PNG encoder (deflate through zlib) written from scratch.

**Editor (GUI + scripted CLI ops share the same core)**
- Tools: **Select** (click to select, drag to move, 8 scale handles), **Node**
  (drag nodes and handles, double-click a segment to insert a curve-preserving
  node, Delete to remove one), **Bezier pen** (click for corners, drag for
  smooth nodes, click the first node to close, Enter to finish), **Rect**,
  **Ellipse**, **Line**, **Text** (click and type).
- Snapping: 8 px grid (cycling 4 / 8 / 16 / off) and object guides — bounding
  box edges and centres of other shapes, within the grid tolerance.
- Layer list (topmost first) with select, Raise / Lower, Delete, Fill and
  Stroke colour cycling; selected shape readout (bbox, node count, text).
- Undo / redo (48 snapshots per session via document serialisation).
- Zoom (buttons, `+`/`-`, wheel), Fit (`0`), pan (middle-drag), status bar with
  cursor coordinates and the last action.
- Keyboard: `V N B R E L T`, `Cmd/Ctrl+Z`, `Shift+Cmd/Ctrl+Z`, `Cmd+S`,
  `Cmd+E`, arrows nudge by the grid step, `S` snap, `G` grid cycle, `F` fill
  cycle, `Delete`.

**Headless CLI**
- `render` SVG → PNG, `info` (text or `--json`), `export` (normalise),
  `edit --op ...` / `--op-file`, `bench`, `gui [--script --screenshot]`,
  `--selftest`, `--version`, `--help`.

## Build & run

Requirements: the C+ compiler (`c+` 0.3.3-alpha on `PATH` or `$CPLUS`),
SDL3 development files and zlib.

```sh
# macOS (Homebrew)
brew install sdl3
apps/cinkscape/build.sh
./apps/cinkscape/bin/cinkscape --selftest

# Linux
sudo apt-get install libsdl3-dev zlib1g-dev     # or your distro's equivalents
apps/cinkscape/build.sh
./apps/cinkscape/bin/cinkscape --version

# Windows (PowerShell): see build.ps1 (SDL3.dll + zlib1.dll next to the exe)
.\apps\cinkscape\build.ps1
```

`build.sh` passes `--release` and writes `apps/cinkscape/bin/cinkscape`; on
macOS arm64 it also copies the release binary to
`apps/cinkscape/dist/cinkscape-macos-arm64`.

The window comes from SDL3 (`stdlib/gfx_sdl3.hp`); the SVG reader, rasteriser,
PNG writer and editor core are plain portable C+ (`-lz -lm`), so every
non-GUI command works anywhere the C+ compiler does.

### CLI examples

```sh
# Rasterise an SVG to a PNG (transparent by default)
cinkscape render samples/logo.svg -o logo.png
cinkscape render samples/shapes.svg -o shapes.png --width 1280 --bg white --supersample 3

# Inspect a document
cinkscape info samples/shapes.svg
cinkscape info samples/shapes.svg --json

# Normalise / round-trip
cinkscape export samples/bezier.svg -o clean.svg

# Scripted editing: draw, style, transform, edit nodes, undo
cinkscape edit empty.svg -o out.svg \
  --op "add-rect 20 20 80 50 fill=#4460e6 radius=8 name=card" \
  --op "add-circle 200 60 30 fill=#ffb020 stroke=#1d2433 sw=4" \
  --op 'add-path "M 40 140 C 80 100 120 180 160 140" fill=none stroke=#e5484d sw=6' \
  --op "select 2" --op "node-split 0 0.5" --op "node-move 1 0 -10"

# Move with snapping to the 8px grid / guides
cinkscape edit in.svg -o out.svg --op "select 0" --op "grid 10" --op "move 3 4"

# Open the editor
cinkscape gui samples/logo.svg

# Replay scripted input and capture the window (how the tests drive the GUI)
cinkscape gui doc.svg --script session.txt
cinkscape gui doc.svg --screenshot window.png --frames 12
```

### Edit ops

| Op | Effect |
| --- | --- |
| `add-rect x y w h`, `add-circle cx cy r`, `add-ellipse cx cy rx ry`, `add-line x1 y1 x2 y2` | create a shape (selects it) |
| `add-text x y "text"`, `add-path "d"` | create text / a path from SVG path data |
| style tokens on any `add-*`: `fill= fill=#hex`, `stroke=#hex`, `sw=N`, `opacity=O`, `radius=N`, `size=N`, `name=id` | initial paint |
| `select i`, `select-none`, `delete`, `clear`, `name txt` | selection / structure |
| `move dx dy` (snapped), `move-raw dx dy`, `scale sx sy [ox oy]`, `bake` | transforms |
| `z-raise`, `z-lower` | z-order |
| `set-fill #hex\|none`, `set-stroke #hex\|none`, `set-width W`, `set-opacity O`, `set-fill-opacity O`, `set-stroke-opacity O` | paint |
| `node-move i dx dy`, `handle-move i in\|out x y`, `node-add pos x y`, `node-split i t`, `node-delete i`, `close-path`, `open-path` | node editing |
| `snap on\|off`, `grid N`, `guides on\|off`, `undo`, `redo` | snapping and history |

An invalid op, index or colour prints `cinkscape: op N ("...") failed: <reason>`
to stderr and exits non-zero without writing the output file.

### GUI scripts (`--script`)

Scripts replay one command per frame through the real SDL event queue
(`SDL_PushEvent`), so the window's own handlers (hit-testing, tools, snapping,
keyboard shortcuts) are what get exercised:

```
key r                       keyboard shortcut (tools, cmd+z, shift+cmd+z, arrows, ...)
drag x1 y1 x2 y2            press, move in 6 steps, release
click x y / dblclick x y    press + release (double-click for node insert)
down / up / move x y        raw pointer events (for pan / freeform drags)
text Hello                  SDL text input (while the text tool is typing)
wait 400                    pause 400 ms (so two presses are not a double-click)
shot out.png                save the window framebuffer as PNG
save out.svg / export out.png
quit
```

## Compatibility matrix

### SVG features

| Feature | Status | Notes |
| --- | --- | --- |
| `<rect>` incl. `rx`/`ry` | ✅ | rounded corners as 8-node cubic path |
| `<circle>`, `<ellipse>` | ✅ | four-cubic approximation (κ = 0.5523) |
| `<line>`, `<polyline>`, `<polygon>` | ✅ | polylines/polygons are stored as paths |
| `<path>` `M L H V C S Q T A Z` + relative | ✅ | arcs converted to ≤ 8 cubics |
| `<text>` | ⚠️ partial | built-in 5×7 bitmap font, `x`, `y`, `font-size`, `text-anchor`; ASCII 32–126 only; no `font-family`, `<tspan>`, `dx`/`dy` or text-on-path |
| `<g>` groups | ⚠️ partial | transforms and presentation attributes are flattened onto children; nesting is not preserved on export |
| `transform` matrix/translate/scale/rotate/skew | ✅ | exported as a single `matrix(...)` |
| `fill`, `stroke`, `stroke-width`, `opacity`, `fill-opacity`, `stroke-opacity` | ✅ | solid colours: `#rgb`, `#rrggbb`, `rgb()`, 34 named colours |
| inline `style="..."` | ✅ | the six paint properties above |
| Gradients, patterns, filters, masks, clip paths | ❌ not supported | `<defs>` is skipped; use solid colours |
| `stroke-linecap` / `stroke-linejoin` / `stroke-dasharray` | ❌ not supported | strokes always use round caps and round joins |
| `<use>`, `<symbol>`, `<image>`, `<marker>` | ❌ not supported | skipped like unknown elements |
| Fill rule `evenodd` | ❌ not supported | fills always use the nonzero winding rule |
| CSS stylesheets (`<style>`) | ❌ not supported | presentation attributes and inline `style` only |
| Display units (`mm`, `in`, `%`) | ⚠️ partial | numeric part is used; `viewBox` maps to pixels |
| Entities, comments, CDATA | ✅ | numeric and the five XML named entities |

### Editor features

| Feature | Status |
| --- | --- |
| Select / move / scale (8 handles) | ✅ |
| Node editing (drag node, drag in/out handle, insert via double-click, delete) | ✅ |
| Bezier pen (corners, smooth drag, close on first node, Enter/Esc) | ✅ |
| Rect / Ellipse / Line / Text tools | ✅ |
| Snapping to grid + other shapes' bounding boxes | ✅ |
| Layer list, raise/lower, delete, fill/stroke cycling | ✅ |
| Undo / redo (48 levels per session) | ✅ |
| Zoom / fit / pan / middle-drag | ✅ |
| Multi-select, rotate handles, grouping, gradient editor | ❌ not implemented |
| Loading and saving from the window (open/save dialog, new document) | ⚠️ open via command line; `Save` overwrites the opened path (or `cinkscape-out.svg`); `PNG` exports next to it |
| Shape limits per document | 192 shapes, 192 nodes per path, 16 subpaths, 160 characters of text |

## Tests

```sh
python3 -m unittest discover -s tests/cinkscape -v
# or through the repository runner
scripts/test-all.sh cinkscape
```

74 tests: CLI basics and negative cases, SVG parsing, raster golden checks
(pure-Python PNG reader, pixel assertions for every primitive, path command,
transform, alpha, anti-aliasing, determinism, output sizes), a librsvg
reference diff, all edit ops with negative cases, and GUI end-to-end sessions
launched from `--script` (draw, move, scale, node insert/handle drag, bezier
pen, text tool, layers panel, toolbar buttons, snapping guides, zoom, undo).
See [tests/cinkscape/README.md](../../tests/cinkscape/README.md).

## Benchmarks

Apple M2, release build; details and method in
[benchmarks/cinkscape/results.md](../../benchmarks/cinkscape/results.md).

| Document | Output | Parse | Rasterise (2×2 SS) | PNG | Total | `rsvg-convert` |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| logo.svg (10 shapes) | 480×320 | 0.007 ms | 18.59 ms | 5.34 ms | **23.93 ms** | 76.06 ms |
| shapes.svg (12 shapes) | 640×400 | 0.009 ms | 32.30 ms | 8.77 ms | **41.07 ms** | 71.21 ms |
| bezier.svg (7 shapes) | 640×400 | 0.007 ms | 50.65 ms | 7.14 ms | **57.79 ms** | 74.47 ms |
| stress.svg (180 shapes) | 800×600 | 0.098 ms | 59.93 ms | 10.36 ms | **70.29 ms** | 147.65 ms |

`rsvg-convert` timings include its process start; a cold `cinkscape render`
adds ~10–15 ms of process start on top of the numbers above. On the same
samples the reference render matches librsvg to a mean absolute RGB difference
of 1.8/255 (1.1 % of pixels differ noticeably — mostly the bitmap font and
round joins). 101 edit ops run in 8.72 ms (0.086 ms/op).

## Layout

```
apps/cinkscape/
  src/main.cp        CLI entry point + edit-op interpreter + selftest hook
  src/common.hp      matrices, colour parsing, number formatting, arc→cubic
  src/svg.hp         document model, SVG parser, SVG writer
  src/geometry.hp    cubic flattening, bounds, hit testing, nearest point
  src/raster.hp      supersampled scanline rasteriser, bitmap text, PNG writer
  src/font5x7.hp     5×7 ASCII glyph table with lowercase
  src/edit.hp        transforms, node editing, snapping, undo/redo
  src/gui.hp         SDL3 window: toolbar, canvas, layers panel, tools, scripted input
  src/selftest.hp    --selftest checks (12)
  samples/           logo.svg, shapes.svg, bezier.svg
  dist/              cinkscape-macos-arm64 (release binary)
  build.sh, build.ps1, screenshots.sh
tests/cinkscape/     test_cinkscape.py + pure-Python PNG reader
benchmarks/cinkscape/ bench.py + results.md
docs/screenshots/cinkscape/  3 window captures
```

## Why C+

The whole editor — parser, rasteriser, PNG encoder, undo/redo and window — is
one translation unit compiled by `c+` in checked mode, with no third-party
libraries beyond SDL3 (window) and zlib (deflate). The C+ nullability
annotations (`CPLUS_NULLABLE`) and bounds checks made the memory-heavy parts
(snapshot history, dynamic point buffers, edge lists) easy to keep correct
during development: the compiler rejected several nullable-pointer mistakes
before they ran. The result is a 220 KB binary that renders a 640×400 SVG to
PNG in ~41 ms on an M2 and edits at ~0.09 ms per operation.
