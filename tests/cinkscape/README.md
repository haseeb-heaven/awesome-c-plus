# cinkscape tests

Python 3 standard-library `unittest` suite (no third-party packages, no
network). `test_cinkscape.py` builds the binary when it is missing or older
than the sources (skip with `CINK_SKIP_BUILD=1`), then exercises the shipped
binary end to end.

```sh
python3 -m unittest discover -s tests/cinkscape -v
# or through the repository runner
scripts/test-all.sh cinkscape
```

74 tests, ~20 s on an Apple M2 (including the SDL3 window sessions).

| Class | What it covers |
| --- | --- |
| `CliBasicsTest` | `--help`, `--version`, `--selftest` (12/12), the release binary in `dist/`, non-zero exits for unknown commands, missing files and bad options |
| `SvgParseTest` | `info --json` on `samples/shapes.svg` (kinds, ids, bboxes, colours, stroke widths, transformed groups), text output, export round-trip stability, entities and nested `<g>`, inline `style`, unknown elements ignored, and malformed inputs (unterminated tag, bad viewBox, truncated path data, non-SVG, zero-size shapes) |
| `RasterTest` | pixel-level assertions with a pure-Python PNG reader (`pngutil.py`): fills, circles/ellipses, stroke width and round caps, hollow strokes, opacity blending, transforms (translate/scale/matrix/rotate), `H V Z`, relative cubic, quadratic + `T` reflection, arcs, polygons/polylines, bitmap text and anchors, supersampled edge coverage, output sizes (`--width`, `--height`, `--scale`), byte-identical determinism, PNG structure, and a reference diff against `rsvg-convert` on both samples (skipped if librsvg is not installed) |
| `EditOpsTest` | every edit op: creating each shape kind, style tokens, move with grid and guide snapping, scaling about centre and a point, z-order effects on the rendered pixels, delete, paint/opacity ops, undo/redo chains and redo-stack clearing, node move/handle move/insert/split (de Casteljau)/delete/close/open, transforming and baking, `clear`, the op pipeline sample, and ~20 negative cases (out-of-range index, wrong shape kind, bad colour, bad opacity, unknown op, bad path data, top/bottom z-order) |
| `BenchSurfaceTest` | `bench` emits valid JSON with positive timings; missing file fails |
| `GuiE2eTest` | opens the real SDL3 window (macOS or `$DISPLAY`) and drives it with `--script` through `SDL_PushEvent`: window screenshot on launch, rect drag → move → handle scale → save/export/undo/redo via keyboard, ellipse/line/text tools (text typed through SDL text input), snap guides from an existing shape, node tool drag + double-click insert + handle drag, bezier pen with a dragged handle and closing click, layers panel select/raise/lower/recolour/delete, every toolbar button, arrow-key nudge and Delete, zoom/fit, unknown script lines ignored, and a missing script file failing cleanly |

## How the GUI tests aim the mouse

`GuiGeom` in `test_cinkscape.py` mirrors the window layout (toolbar 46 px,
layers panel 224 px, status bar 26 px, canvas `956×688` at the default
`1180×760` window) and the initial fit (`zoom = min(canvas/viewBox) * 0.92`,
centred), so a script can click exact document coordinates. Values are snapped
by the app (8 px grid, object guides), and the assertions check those snapped
results.

`pngutil.py` decodes 8-bit RGB/RGBA non-interlaced PNGs with all five row
filters, so both cinkscape's own PNGs and `rsvg-convert` output can be compared.
