# cgimp tests

End-to-end tests for the C+ raster image editor `cgimp`
(`apps/cgimp`). Zero third-party dependencies: PNG fixtures are read/written by
the small pure-Python codec in `pnglib.py`.

```sh
python3 -m pytest tests/cgimp -q          # or: scripts/test-all.sh cgimp
python3 tests/cgimp/test_cgimp.py         # plain unittest also works
```

`setUpModule` builds `apps/cgimp/build.sh` unless `CGIMP_SKIP_BUILD=1` and the
binary already exists. `CGIMP_SKIP_GUI=1` skips the macOS real-window test.

## What is covered

| Class | Tests | Scope |
| --- | --- | --- |
| `TestCliBasics` | 6 | release binary presence/version, `--help`, `--version`, `--selftest` (77 internal checks, 77/77), `new` + `info --json`, gradients, transparent canvas |
| `TestFilters` | 9 | golden maths vs independent Python references for blur (gaussian kernel), sharpen (unsharp mask), levels, threshold, grayscale, invert, brightness, contrast; alpha handling; flat-image invariants; symmetry |
| `TestGeometry` | 8 | exact nearest resize, bilinear averages, aspect-preserving resize, `--scale`, crop, exact 90/180/270/−90 rotations and 360° identity, arbitrary-angle rotation with `--bg`, flips |
| `TestFormats` | 6 | PNG lossless round-trip including alpha, BMP round-trip and white alpha flattening, JPEG lossy round-trip within tolerance, quality option effect, format sniffing |
| `TestPipelineAndSample` | 2 | six-step CLI pipeline ending in a strict binary threshold; bundled sample validity |
| `TestNegative` | 7 | 50+ negative cases: missing command, missing/corrupt input, unknown filter/option, every out-of-range parameter, crop outside the image, bad output extension, unwritable path, usage errors — asserting exit code 2 (usage) or 1 (I/O) and a `cgimp:` message on stderr, and that no output file is written on failure |
| `TestGuiDummy` | 15 | GUI end-to-end on `SDL_VIDEO_DRIVER=dummy`: scripted sessions push real SDL mouse / keyboard / text / wheel events through the normal event loop. Covers brush/pencil/eraser strokes and soft edges, flood fill, rect + lasso selections, selection-restricted fill/clear, move tool (layer and lifted selection), undo/redo (script + `Ctrl+Z`/`Ctrl+Y`), menu navigation and filter dialogs (blur, threshold, rotate, scale, crop to selection, flip), layer panel buttons and palette clicks, tool strip and size buttons, Save As / Open / New dialogs with invalid inputs, screenshot framebuffer checks, shot flag, zoom/pan invariance, empty-document safety |
| `TestGuiWindowMac` | 2 (macOS) | real Cocoa SDL3 window: one scripted session renders a 1280×800 frame with no dummy driver (chrome + image pixels checked); the other waits for the window and asserts its title (`cgimp - landscape.png`) through System Events (skips gracefully when automation access is unavailable) |

## Helpers

- `pnglib.py` — minimal PNG reader/writer (`read_png`, `write_png`,
  `parse_png`, `make_image`) so tests can inspect exact pixels and build
  fixtures without Pillow or numpy.
- The GUI tests compute window coordinates for chrome clicks (`uiclick`) from
  the documented 1280×800 layout (panel buttons `+ Dup Del Up Dn Mrg` at
  `y = win_h - 58`, palette swatches, tool strip, layer eye column).
