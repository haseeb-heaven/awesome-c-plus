# pixel-studio

Modern C+ desktop port of the Goose pixel-art & sprite studio
(`awesome-goose/src/gui/pixel_studio/pixel_studio.goose`). A three-pane
creative workstation — tool rail, interactive pixel canvas, and a live 1:1
preview with palette and RGB sliders — rendered into an SDL3 window with
HiDPI scaling.

![pixel-studio window: 16x16 Goose mascot on the canvas, live preview, 16-colour palette and RGB sliders](../../docs/screenshots/pixel-studio/pixel-studio.png)

## Features

- **Three-pane layout** — left tool rail, centre canvas pane, right inspector
  pane, plus the top bar and status line, with the same dark slate palette and
  proportions as the Goose original (980×640, HiDPI-aware through the shared
  `apps/common/cui.hp` toolkit).
- **Tools** — Brush, Eraser, Fill Bucket (non-recursive FIFO flood fill),
  Eyedropper (picks a canvas pixel's colour and returns to Brush), 1px/2px
  brush size and a **Mirror X** symmetry toggle. Right-click always erases.
- **Canvases** — 16×16 and 24×24 grids, toggleable grid overlay, and a
  checkerboard backdrop for transparent (`alpha = 0`) cells.
- **16-level Undo / Redo** — every stroke (release), fill, clear, canvas-size
  change and preset load pushes a full snapshot (`grid_n` + 576 pixels); the
  history ring matches the Goose `push_snapshot` / `undo` / `redo` semantics.
- **Goose mascot preset** — the handcrafted 16×16 red-capped adventurer goose
  with orange beak and feet, loaded at start-up and from the **Goose Sprite**
  button.
- **Inspector** — live 1:1 sprite preview, active colour swatch with hex
  label (`#RRGGBB`), the 16-colour palette grid (selected colour highlighted)
  and three RGB sliders (0–255).
- **Export dialog** — file name field, `PNG (16x Crisp)` (256×256),
  `PNG (1:1)` (grid-sized) and `PPM (P6)` formats, Desktop / Current Folder
  destination, `Save to: …` preview, Save Now / Close, and success/failure
  feedback. PPM writes a binary `P6\nN N\n255\n` header + RGB payload (alpha-0
  cells become `#121620`), PNG uses `stb_image_write`.
- **Headless modes** — `--selftest`, `--demo`, `--frames`, `--shot`,
  `--script`, `--bench` and `--export-test` drive the real binary without a
  window (used by the tests and benchmarks).

## Why C+

The Goose original depends on the Goose runtime (`gfx`, `ui`, embedded
Roboto font, GC strings). This port keeps the state machine intact but
renders through the shared Modern C+ `cui.hp` toolkit — SDL3 renderer,
`stb_truetype` glyph atlas, rounded rects, sliders, text edit and a scripted
input engine — so the app builds as a single static-ish native binary
(301 KB) with no runtime, no GC and no external UI library beyond SDL3. The
same source compiles on macOS and Linux; the pure logic (sprite, brush,
flood fill, history, export buffers) is exercised headlessly by `--selftest`.

## Build and run

Requires the C+ compiler (0.4.0-alpha), SDL3 (`brew install sdl3` on macOS,
`apt-get install libsdl3-dev` on Linux) and `clang` (for the vendored
`stb_truetype` / `stb_image_write` object shipped with the C+ SDK).

```sh
./build.sh                     # -> bin/pixel-studio (+ dist/pixel-studio-macos-arm64)
./bin/pixel-studio            # opens the SDL3 window with the Goose mascot
./bin/pixel-studio --demo     # same, with the demo status line
./bin/pixel-studio --selftest # headless logic/export checks
```

On Windows, build under WSL2 with `bash apps/pixel-studio/build.sh` (see
`build.ps1` for the reason and steps).

| Flag | Purpose |
| --- | --- |
| `--selftest` (alias `--test`) | run the 13 sprite/brush/mirror/flood-fill/history/export checks and exit |
| `--demo` | start with the Goose mascot demo status line |
| `--frames N` | render N frames then exit |
| `--shot FILE` (alias `--screenshot`) | save the final frame as a PNG |
| `--script FILE` | replay real input events from a script |
| `--bench N` | render N frames with vsync off and print a JSON timing row |
| `--export-test FILE` | export the mascot as a 256×256 PNG and exit |
| `--help` | list flags |

### Script commands

`click x y`, `down x y`, `up x y`, `move x y`, `drag x0 y0 x1 y1 [steps]`,
`key name` (e.g. `key escape`, `key backspace`), `type text`,
`wait N`, `shot FILE`, and the app-level `run state`, which prints:

```text
STATE {"grid":16,"tool":"brush","brush_size":1,"mirror_x":false,"show_grid":true,
       "r":249,"g":115,"b":22,"hex":"#F97316","hist_pos":1,"hist_len":1,
       "painted":256,"hash":2991679521,"dialog":false,"fmt":"png16",
       "to_desktop":true,"name":"goose_sprite","status":"Loaded 16x16 Goose Mascot preset."}
```

### Scripted session example

```text
click 780 27          # Clear canvas
wait 1
click 96.6 357        # Mirror X: OFF -> ON
wait 1
click 805 373         # Tangerine palette swatch
wait 1
click 280.9 193.4     # paint cell (2, 3) and its mirror
wait 1
run state
click 900.5 27        # Export...
wait 1
click 610 350         # Current Folder
wait 1
click 370 421         # Save Now -> ./goose_sprite.png
shot /tmp/pixel_studio.png
```

## Browser (WebAssembly)

The same `src/main.cp` and shared `apps/common/cui.hp` toolkit also compile to
`web/wasm/pixel-studio.wasm` with `web/build-wasm.sh pixel-studio`: the lowered C runs
against the wasm SDL3 shim (`web/wasm_shim/sdl3inc/SDL3/SDL.h` +
`sdl3_wasm.c`), which paints the renderer into an RGBA framebuffer and feeds it
pointer/keyboard/text events; the embedded Barlow font replaces the system
font files. The wrapper `wasm/pixel-studio_wasm.c` renames `main()` away, reuses
the `StudioApp` state plus the `PixelStudio` canvas, tools, palette, sliders
and history,
and exports `cp_init/cp_frame/cp_pointer/cp_key/cp_text/cp_sound/cp_state`.
`web/cui.js` blits the framebuffer to a canvas and forwards pointer painting/right-click erase, tool/palette/slider clicks and the export dialog; exported PNG/PPM files are written into the virtual FS and offered to the browser as downloads.

Play in browser: https://haseeb-heaven.github.io/awesome-c-plus/?app=pixel-studio
(or open `web/index.html?app=pixel-studio` locally). Verified headlessly by
`node tests/wasm/smoke.mjs` and in real Chrome by
`node tests/wasm/cui_browser.mjs`.

## Tests

```sh
python3 -m unittest discover -s tests/pixel-studio -v
```

22 zero-dependency unittest cases cover the selftest, help, scripted clicks
on every toolbar/tool/palette/slider control, canvas drag strokes, mirror-X,
flood fill on 16×16 and 24×24, Eyedropper, Eraser, preset restore, undo/redo
bounds, the export dialog writing PNG (16x and 1:1) and PPM files, Escape
handling, screenshots (PNG header + colour checks), `--export-test`, the
benchmark JSON row and the dist binary. See `tests/pixel-studio/README.md`.

## Benchmark

Measured on an Apple Silicon MacBook Pro (arm64, macOS) with the release
binary, headless (`SDL_VIDEO_DRIVER=dummy`, vsync off) via
`python3 benchmarks/pixel-studio/bench.py`:

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 247.0 ms | 2.058 ms | 486 |
| 300 | 570.4 ms | 1.901 ms | 526 |
| 600 | 1194.8 ms | 1.991 ms | 502 |

About 2.0 ms per software-drawn frame including the 16×16 canvas with grid
overlay, preview, palette and sliders; 301 KB release binary. The Goose
original has no comparable headless benchmark, so no external baseline is
quoted. Details in `benchmarks/pixel-studio/results.md`.

## Port notes / parity vs the Goose original

`Pixel`, `Snapshot`, `PixelStudio` (`push_snapshot`, `undo`, `redo`,
`clear_canvas`, `set_pixel`, `apply_brush`, `flood_fill`, `load_goose_sprite`,
`palette_color`, `build_ppm_bytes`, `build_rgba_bytes`, `export_sprite_file`)
and `StudioApp` (export dialog, `do_export`, `ui()`) are Modern C+ classes
mirroring the Goose behaviour one-to-one, including the
16-level history ring and its `hist_pos`/`hist_len` edge cases, the 16-colour
palette, the 16×16 mascot bitmap and the PPM/PNG export layouts. The layout
(top bar of `[0.22, 0.11, 0.11, 0.11, 0.10, 0.10, 0.10, 0.15]` columns, body
of `[0.18, 0.54, 0.28]` panes, right-pane preview/swatch/palette/sliders and
the 500×300 Export Sprite popup) uses the same colours, labels and button
styles through `cui.hp`.

Intentional differences:

- **Rendering toolkit** — Goose `gfx`/`ui` widgets are replaced by the shared
  C+ `cui.hp` immediate-mode toolkit (SDL3 renderer + `stb_truetype` ASCII
  atlas). Non-ASCII glyphs such as `·` are drawn as ASCII separators in the
  status bar.
- **Flood-fill queue capacity** — the Goose original sized its FIFO at 1024
  entries, which stalls a full 24×24 fill at ~279 of 576 cells. This port
  sizes the same non-recursive FIFO at 4096 entries so a blank 24×24 canvas
  fills completely (verified by tests); 16×16 behaviour is unchanged.
- **PNG export** — the original uploads the RGBA buffer to a GPU texture and
  reads it back; this port encodes the same buffer directly with
  `stbi_write_png` (16x crisp = 256×256, 1:1 = grid size), so export also
  works without a window.
- **Export write** — `write_file_atomic` maps to a direct `fopen`/`fwrite`/
  `fclose` of the complete buffer; failure is reported through the same
  dialog feedback and status messages.
- **Script engine** — scripted `click` events are processed as a press+release
  within one frame, so a plain click paints the hovered cell; multi-cell
  strokes in scripts use `down` / `move` / `up` across frames.
