# cgimp — raster image editor in C+

`cgimp` is a layered raster image editor written in **Modern C+** (`.cp` + `.hp`,
default safe mode — no `--legacy-c`). It ships as one binary with two faces:

- an **interactive SDL3 editor** (`cgimp gui [FILE]`) with a menu bar, tool strip,
  colour palette, layer panel, canvas zoom/pan, model dialogs and 32-step
  undo/redo;
- a **headless CLI** (`cgimp filter|resize|crop|rotate|flip|convert|new|info`)
  for scripted image pipelines and CI.

Image decoding/encoding goes through `stb_image` / `stb_image_write` (C ABI,
vendored with the C+ SDK), the window and UI are SDL3, and text is rasterised
from the system font with `stb_truetype`.

![cgimp editing a landscape: two layers, brush strokes and a rectangular selection](../../docs/screenshots/cgimp/cgimp-editing.png)

*A real session on the bundled `samples/landscape.png`: two layers, a soft brush
stroke, a brush line and an active rectangular selection (marching ants).*

![cgimp native macOS window](../../docs/screenshots/cgimp/cgimp-editor.png)

*The native macOS window (`cgimp gui samples/landscape.png`) captured live.*

![cgimp in the browser: landscape sample with brush strokes, a filled selection, a lasso selection and a second layer](../../docs/screenshots/cgimp/cgimp-browser.png)

*cgimp compiled to WebAssembly running in the browser: brush and pencil strokes, a
flood-filled rectangular selection, an active lasso selection (marching ants), a
second layer, and the tool/palette/filter/layer panels around the canvas.*

![cgimp browser export: merged layers after grayscale, contrast and blur inside a selection, cropped and exported to PNG](../../docs/screenshots/cgimp/cgimp-browser-export.png)

*The same browser session after merging layers, applying grayscale + contrast
(and gaussian blur inside the lasso selection), cropping to a rectangular
selection and exporting the flattened document as PNG.*

## Why C+?

- The whole editor — image maths, layers, selection masks, history and the SDL3
  UI — is one C+ translation unit (`src/cgimp.cp` including five `.hp` modules)
  and compiles in ~40 s on an M-series MacBook Pro.
- C+ default safe mode catches the mistakes raster code is prone to: nullability
  is checked (`CPLUS_NULLABLE`, `nullptr`), integer overflow and out-of-range
  memory are checked by the sanitiser passes, and `fclose` use-after-close is a
  compile error.
- The C ABI is preserved, so the public-domain `stb_image` codec object and the
  SDL3 C library link straight into the artifact — no wrappers, no FFI layer.

## Features

### Image model

| Area | What is implemented |
| --- | --- |
| Pixels | 8-bit RGBA, straight (non-premultiplied) alpha, RGBA8 containers; bilinear resampling happens in premultiplied space to avoid dark fringes |
| Layers | Stack of up to 32 RGBA layers; add, duplicate, delete, raise, lower, merge down, show/hide toggle, per-layer opacity and blend mode (`normal`, `multiply`, `screen`) in the model and compositor |
| Selection | Rectangle and lasso (freehand polygon) masks, select all / none / invert, selection-restricted painting, filling, clearing, filtering, moving and "crop to selection"; marching-ants outline |
| Painting | Soft round **brush** (anti-aliased edge, sizes 1–200), hard **pencil**, **eraser** (alpha erase), **flood fill** (contiguous, tolerance 16, honours the selection), **move** tool for layers or lifted selections |
| Transforms | Move, scale image (bilinear), crop (canvas crop tool with Enter/Esc, plus crop-to-selection), rotate 90° CW/CCW/180° (exact, lossless), rotate any angle (premultiplied bilinear, canvas grows to fit, background colour or transparent), flip horizontal/vertical |
| Filters | Gaussian blur (separable, any sigma 0–100), unsharp-mask sharpen, levels (black/white/gamma), threshold (BT.601 luma), grayscale, invert, brightness, contrast — every filter honours the active selection |
| Undo / redo | Snapshot history, 32 steps, for every document mutation (paint, fill, erase, clear, move, layers, filters, geometry) |
| Files | Import PNG, JPEG, BMP (+TGA); export PNG (RGBA), JPEG (quality 1–100, alpha flattened over white), BMP (24-bit over white); format chosen by extension |
| View | Zoom 2%–6400% around the cursor, wheel zoom, space-drag / middle-drag pan, fit to window, 100%, checkerboard for transparency, live brush-size cursor |

### Honest feature + compatibility matrix

| Capability | GUI | CLI | Notes / known gaps |
| --- | :---: | :---: | --- |
| Layers (add / dup / delete / reorder / merge / visibility) | ✅ | — | Layer **opacity** and **blend mode** exist in the model and compositor, but the panel does not expose a slider or selector yet — new layers are 100% Normal |
| Rect + lasso selection | ✅ | — | Binary masks only: no feathered/painted selection, no add/subtract modes, no invert-to-old-selection transform after canvas crop/resize (selection is cleared) |
| Brush / pencil / eraser / fill / move | ✅ | — | Soft round brush only (no hardness/texture dynamics, no stabiliser); flood-fill tolerance is fixed at 16; no gradient tool |
| Filters (blur, sharpen, levels, threshold, grayscale, invert, brightness, contrast) | ✅ | ✅ | Blur filters all four channels; sharpen/levels/etc. act on RGB and keep alpha |
| Resize / scale, crop, rotate, flip | ✅ | ✅ | GUI scaling is bilinear only (no nearest option in the dialog); CLI offers nearest and bilinear |
| Undo / redo | ✅ | — | 32 full-document snapshots (memory ≈ 32 × document size); no history panel |
| PNG / JPEG / BMP import | ✅ | ✅ | No WebP, TIFF, GIF, EXR or 16-bit-per-channel images; no EXIF orientation handling |
| PNG / JPEG / BMP export | ✅ | ✅ | No animated formats; JPEG quality is fixed at 92 in the GUI |
| Zoom / pan | ✅ | — | View state is not saved with the document |
| Scripted session driver (`--script`) | ✅ | — | Used by e2e tests and CI; see below |

Not implemented (and not claimed): text tool, clone/heal/smudge/dodge/burn tools,
gradients, pattern fills, layer masks, adjustment layers, colour picker
(eyedropper) — colour is chosen from the 16-swatch palette, free-transform
handles, save-to-project-file (`.xcf`/PSD-like layered format) — the GUI saves
the flattened composite.

### Platform support

| Platform | Status |
| --- | --- |
| macOS arm64 | ✅ Shipped: `dist/cgimp-macos-arm64` (Homebrew SDL3 at `/opt/homebrew`) |
| Browser (wasm32) | ✅ Shipped: `web/wasm/cgimp.wasm` (rebuild with `web/build-wasm.sh cgimp`); Play at `web/index.html?app=cgimp` or from the showcase gallery |
| Linux x86_64 | Builds from source with `./build.sh` when the C+ toolchain, `clang` and SDL3 dev files (`pkg-config sdl3`) are present; the text renderer falls back to DejaVu Sans. Not shipped as a binary in this repository. |
| Windows | `build.ps1` is best-effort and untested (C+ on Windows + SDL3 via vcpkg); it exits with a clear error when the prerequisites are missing |


## Browser build (WebAssembly)

The editor also runs in the browser: open `web/index.html?app=cgimp` (or click
**Run in browser** on the cgimp card in the showcase gallery). The page loads
the bundled `samples/landscape.png` as the starter document, and every edit is
performed by the same C+ editor core as the native binary.

- **Core** — [`apps/cgimp/wasm/cgimp_core.cp`](wasm/cgimp_core.cp) includes
  `cgimp_doc.hp` (the shared image, filter, selection, ops, layer and history
  modules) and adds a small facade for the browser canvas. No SDL3, no stb
  codecs: RGBA pixels travel in/out as buffers.
- **Exports** — [`apps/cgimp/wasm/cgimp_wasm.cp`](wasm/cgimp_wasm.cp) exposes
  `cp_init`, `cp_load_rgba`, `cp_begin_stroke/cp_stroke_to/cp_end_stroke`,
  `cp_rect_select`, `cp_lasso_begin/add/commit`, `cp_fill_at`,
  `cp_fill_selection`, `cp_apply_filter`, `cp_crop`, `cp_crop_to_selection`,
  `cp_add_layer`, `cp_undo/cp_redo` and `cp_fb/cp_w/cp_h/cp_hash`.
- **Pipeline** — `web/build-wasm.sh cgimp` flattens the `.hp` headers, lowers
  with `c+ --emit-c`, and compiles with `clang --target=wasm32 -nostdlib` plus
  the freestanding mini-libc in `web/wasm_shim/`.
- **Page UI** — [`web/cgimp.js`](../../web/cgimp.js) draws the tool strip,
  colour palette, selection/filter/layer panels and canvas overlay (marching
  ants, crop/lasso preview). PNG export encodes the composite with the
  browser's PNG encoder.

What works in the browser: brush, pencil, eraser, flood fill, rect + lasso
selection (select all / none / invert / fill / clear / crop to selection),
crop, rotate 90°, flip, gaussian blur, sharpen, grayscale, invert, contrast,
brightness, threshold, layers (add / duplicate / delete / reorder / merge /
visibility / select), undo/redo, load a local PNG/JPEG/BMP, and **Export PNG**.

Honest browser gaps: the chrome is HTML/CSS around the canvas rather than the
SDL3 window's own drawing; there are no modal dialogs (scale / levels / rotate
angle), no zoom/pan, no move tool, no layer opacity/blend controls, and history
keeps 16 snapshots (native has 32). Image loading caps each dimension at 1600 px
and the wasm heap is 96 MiB; JPEG/BMP output, the scripted `--script` driver and
the headless CLI are native-only. Tests run the wasm module under Node:
`node tests/wasm/smoke.mjs` and `python3 -m unittest tests/wasm/test_wasm.py`.

## Build

Prerequisites:

- C+ toolchain v0.3.3-alpha (`c+` on `PATH`, or `CPLUS=/path/to/c+`; the SDK is
  detected at `~/.capy/work/cplus-sdk`, or set `CPLUS_SDK_DIR`). The vendored
  `third_party/stb` headers are taken from the SDK.
- `clang` (to compile the `stb_image` C object once) and `libm`.
- SDL3 development files: macOS `brew install sdl3`; Linux `libsdl3-dev`
  (discovered with `pkg-config`).

```sh
# macOS / Linux
./apps/cgimp/build.sh            # release build + dist/cgimp-macos-arm64
./apps/cgimp/build.sh --debug    # unoptimised debug build

# or through the repository scripts
scripts/build-all.sh cgimp
```

The binary lands at `apps/cgimp/bin/cgimp` (release copies it to
`apps/cgimp/dist/cgimp-macos-arm64`). Windows: see `build.ps1`.

## Run

```sh
cgimp gui [FILE]                    # interactive editor, optionally opening FILE
cgimp gui FILE --shot out.png       # render the first frame to PNG and exit (CI)
cgimp --help | --version | --selftest
```

### Headless CLI

```sh
cgimp info samples/landscape.png [--json]
cgimp filter blur      in.png out.png --sigma 2.0
cgimp filter sharpen   in.png out.png --amount 1.0
cgimp filter levels    in.png out.png --black 20 --white 220 --gamma 1.6
cgimp filter threshold in.png out.png --level 128
cgimp filter grayscale in.png out.png
cgimp filter invert    in.png out.png
cgimp filter brightness in.png out.png --delta 0.1
cgimp filter contrast  in.png out.png --amount 0.2
cgimp resize in.png out.png --width 640 --height 480 --filter bilinear   # or --scale 0.5
cgimp crop   in.png out.png --x 100 --y 60 --width 400 --height 300
cgimp rotate in.png out.png --angle 90 [--bg ff8800]
cgimp flip   in.png out.png --horizontal            # or --vertical
cgimp convert in.png out.jpg --quality 90           # PNG / JPEG / BMP by extension
cgimp new 800x600 out.png [--color 1e88e5] [--gradient 102030:f0e0d0 [--vertical]]
```

Conventions: exit code `0` success, `2` usage error (bad option, bad value,
unknown filter, output outside the image, unsupported extension), `1` I/O or
decode error. Colours accept `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa`, names
(`red`, `white`, `transparent`, …). Every command prints a one-line summary.

### GUI tour

- **Menu bar** — File (New, Open, Save, Save As, Quit), Edit (Undo, Redo, Clear,
  Fill), Image (Scale, Crop to Selection, Rotate 90 CW / 90 CCW / 180 / any
  angle, Flip H/V), Filters (Gaussian Blur, Sharpen, Levels, Threshold,
  Grayscale, Invert, Brightness, Contrast), Select (All, None, Invert), View
  (Zoom In/Out, Fit, 100%).
- **Tool strip** (left): Move `V`, Rect Select `R`, Lasso `L`, Brush `B`,
  Pencil `N`, Eraser `E`, Fill `G`, Crop `C`.
- **Panel** (right): 16-colour palette + current colour swatch, brush size
  `-`/`+` (also `[` / `]`), layer rows with visibility eye and active highlight,
  and layer buttons `+`, `Dup`, `Del`, `Up`, `Dn`, `Mrg`.
- **Canvas**: wheel zooms at the cursor, space+drag or middle-drag pans, the
  brush cursor shows the live brush diameter. Crop: drag a rectangle then
  `Enter` to apply or `Esc` to cancel.
- **Dialogs**: modal text prompts (size, sigma, levels…); the prefilled value is
  replaced as soon as you type. `Enter` confirms, `Esc` cancels, `Backspace`
  edits.
- **Shortcuts**: `Ctrl+N/O/S/Shift+S`, `Ctrl+Z`, `Ctrl+Y`/`Ctrl+Shift+Z`,
  `Ctrl+A`/`Ctrl+D`/`Ctrl+I`, `Ctrl+0` fit, `Ctrl+1` 100%, `Ctrl+±` zoom,
  `Del` clear, `Shift+Del` fill, `Ctrl+Q` quit.

### Scripted sessions (`--script FILE`)

A script drives the real event loop with synthetic SDL mouse/keyboard/text events
(so the same code paths as a human are exercised). One command per frame; the
app quits when the script ends.

| Command | Meaning |
| --- | --- |
| `open PATH`, `new WxH` | load a document / create a white canvas |
| `tool NAME` | `move`, `rect`, `lasso`, `brush`, `pencil`, `eraser`, `fill`, `crop` (or a single hotkey letter) |
| `color HEX`, `size N` | foreground colour and brush size |
| `drag X0 Y0 X1 Y1 [STEPS]`, `click X Y`, `mousedown X Y`, `moveto X Y`, `mouseup X Y` | mouse gestures in **image** coordinates (converted to window coordinates through the live view transform) |
| `uiclick X Y`, `wheel DY` | raw window-coordinate click (chrome, panels) and mouse wheel |
| `key COMBO`, `type TEXT`, `input TEXT` | keyboard, text input (`ctrl+z`, `ctrl+shift+s`, `enter`, `escape`, `backspace`, …) |
| `menu MENU ITEM` | open a menu by title and click an item (by label prefix or index) |
| `fx NAME ARGS…` | apply a filter directly (`blur 1.5`, `levels 0 255 1.6`, …) |
| `action NAME` | `layer-add`, `layer-dup`, `layer-del`, `layer-up`, `layer-down`, `layer-merge`, `clear`, `fill`, `crop-to-selection`, `rot90`, `rot270`, `rot180`, `flip-h`, `flip-v` |
| `select rect X Y W H`, `select all`, `select none`, `select invert` | selection |
| `zoom P`, `zoomin`, `zoomout`, `fit` | view |
| `undo`, `redo`, `save PATH`, `dump PATH`, `shot PATH`, `state`, `wait FRAMES`, `quit` | misc; `dump` writes the flattened document, `shot` writes the rendered window framebuffer, `state` prints `state tool=… zoom=… doc=WxH layers=N …` |

## Tests

```sh
python3 -m pytest tests/cgimp -q          # 55 tests: CLI golden maths, GUI e2e, real window
# or
scripts/test-all.sh cgimp
```

The suite (see [tests/cgimp/README.md](../../tests/cgimp/README.md)) covers the
built-in `--selftest` (77 assertions), golden filter maths against independent
Python references, geometry exactness, PNG/BMP lossless and JPEG lossy
round-trips, negative/usage-error cases, the demo image, 15 GUI end-to-end
sessions driven on SDL's dummy video driver and two real macOS window checks.

```sh
cgimp --selftest      # 77/77 checks: colour parsing, blend maths, filters,
                      # geometry, strokes, layers, history, PNG/BMP/JPEG IO
```

## Benchmarks

`python3 benchmarks/cgimp/bench.py --runs 5` — medians on an Apple Silicon
MacBook Pro (arm64, macOS 27.2.1), C+ 0.3.3-alpha release build vs ImageMagick
(`magick`) on the same 960×600 sample. Full method and notes:
[benchmarks/cgimp/results.md](../../benchmarks/cgimp/results.md).

| Operation | cgimp | Peak RSS | ImageMagick baseline |
| --- | ---: | ---: | ---: |
| `--selftest` (77 checks) | 14.9 ms | 7.8 MB | — |
| `info --json` 960×600 | 23.5 ms | 12.1 MB | — |
| PNG decode + encode 960×600 | 47.6 ms | 12.8 MB | 148.5 ms |
| Gaussian blur σ=2 960×600 | 99.5 ms | 21.6 MB | 1,070.2 ms |
| Threshold 128 960×600 | 44.8 ms | 12.4 MB | 61.5 ms |
| Grayscale 960×600 | 62.4 ms | 12.5 MB | 101.3 ms |
| Resize 200% bilinear 960×600 → 1920×1200 | 322.5 ms | 31.4 MB | 728.5 ms |
| Rotate 90° 960×600 | 58.8 ms | 12.8 MB | 279.1 ms |
| Rotate 45° (resampled) 960×600 | 134.0 ms | 23.2 MB | 378.7 ms |
| Gaussian blur σ=3 1920×1080 | 275.8 ms | 62.3 MB | 7,766.5 ms |
| JPEG encode q=90 960×600 | 29.0 ms | 13.6 MB | 20.6 ms (**cgimp is 1.4× slower**) |
| GUI cold start → first frame (dummy SDL driver) | 106.8 ms | — | — |

Binary size: **385,912 bytes** (release, macOS arm64, links system SDL3).

## Design

```text
src/cgimp.h         shared types: CgRgba, colour/number parsing, format sniffing
src/cgimp_image.hp  CgImage (RGBA8): alloc/copy, pixel get/set, source-over blend,
                    stb_image / stb_image_write (PNG/JPEG/BMP), image statistics
src/cgimp_filter.hp gaussian blur, unsharp sharpen, levels, threshold, grayscale,
                    invert, brightness, contrast, masked blend
src/cgimp_sel.hp    selection masks: rect/polygon rasterisers, invert, bbox, count
src/cgimp_ops.hp    premultiplied bilinear sampling, resize/scale, crop, exact and
                    arbitrary rotate, flip, layer compositor with blend modes,
                    flood fill, brush/pencil/eraser stroke engine, fill/clear
src/cgimp_doc.hp    layers, document transforms, selection API, filter dispatch,
                    32-state undo/redo history
src/cgimp_gui.hp    SDL3 editor: layout, glyph atlas (stb_truetype), rendering,
                    mouse/keyboard/text state machine, dialogs, script driver
src/cgimp.cp        CLI entry point: info, filter, resize, crop, rotate, flip,
                    convert, new, --selftest, main dispatch
samples/            landscape.png (960x600) + generate_sample.py (pure-Python PNG)
```

Notable implementation details:

- **Strokes** accumulate coverage into a per-stroke mask and repaint touched
  pixels from a snapshot of the layer taken at stroke start, so overlapping
  round stamps never darken soft edges and one stroke is exactly one history
  step.
- **Bilinear resampling** (resize, arbitrary rotate) interpolates premultiplied
  RGBA and unpremultiplies afterwards, so transparent pixels do not bleed black.
- **History** is snapshot-based (`CgDoc` clones) with a 32-state cap; the oldest
  state is dropped when the cap is reached.
- **GUI text** is baked once into a glyph atlas from the first available system
  font (Arial, Helvetica, DejaVu Sans, Liberation Sans) and tinted per draw call.

## Tests and sample assets

- `samples/landscape.png` — generated by `python3 samples/generate_sample.py`.
- `docs/screenshots/cgimp/cgimp-editor.png` — live macOS window capture.
- `docs/screenshots/cgimp/cgimp-editing.png` — a scripted editing session.
- `docs/screenshots/cgimp/cgimp-browser.png` — the WebAssembly editor in a browser (brush, fill, lasso selection, second layer).
- `docs/screenshots/cgimp/cgimp-browser-export.png` — browser grayscale/contrast/blur, crop and PNG export.
