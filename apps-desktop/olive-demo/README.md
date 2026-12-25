# olive.c demos (still frame + interactive SDL3)

A minimal, self-contained proof that the [olive.c](https://github.com/tsoding/olive.c)
single-header 2D software renderer builds and produces real framebuffer output
in this repository. Two demos are provided:

- `triangle_demo.cp` - deterministic still frame written as a binary P6 PPM.
- `olive_sdl_demo.cp` - interactive SDL3 window with mouse/keyboard controls;
  a fixed proof mode writes a real SDL framebuffer capture (BMP and PNG).

Neither needs assets, fonts or network access at run time.

## Provenance

Fetched 2026-11-28 with `gh api repos/tsoding/olive.c/contents/<path>` at
upstream commit `e2a3edb585ea643717f4f0d7f927ee83c9ec472c`; only these files
were used:

- `olive.c` - verbatim upstream single-header renderer.
- `LICENSE` - verbatim upstream license text.
- `triangle_demo.cp` - a small adaptation of upstream `demos/triangle.c`.
- `olive_sdl_demo.cp` - adaptation of the same shapes with an SDL3 platform layer.

Upstream `vc.c` (the interactive platform layer) was not used, nor were
`assets/`, `wasm/`, `docs/`, `fonts/` or the rest of the upstream repo.

## License

olive.c is Copyright 2022 Alexey Kutepov <reximkut@gmail.com> and MIT-licensed;
the full license text is in `LICENSE` and reproduced in the header of
`olive.c`. Both demo sources are derived from MIT-licensed upstream examples
and carry the same notice. The rest of this repository keeps its own licensing.

## Still-frame demo

```sh
./build.sh && ./bin/triangle_demo
```

Builds the Modern C+ demo with the repository compiler in default mode (`CPLUS_BIN` overrides the path) and falls back to plain clang. Prints:

```
OLIVE_DEMO PASS compiler=c+ bytes=230415 sha256=8c7784763ad0558d1783830f7116e01ad7f2036fa394f11018069ad0d001977d
```

## Interactive SDL3 demo

`olive_sdl_demo.cp` renders the olive.c software framebuffer into an SDL3
texture and scales it to a 640x480 window. Controls:

| Input | Action |
| --- | --- |
| Mouse move | Move the circle |
| Left click or C | Cycle circle color |
| Space | Toggle the triangle |
| R | Reset color |
| Esc or close window | Quit |

Build and run interactively:

```sh
# From apps-desktop/olive-demo:
C=../../../build/c+
$C olive_sdl_demo.cp --default --no-werror --sanitize=none -I. -I/opt/homebrew/include \
  -o /tmp/olive_sdl -- -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 \
  -framework Cocoa -framework OpenGL -framework GLUT -framework CoreVideo \
  -framework IOKit -framework QuartzCore
/tmp/olive_sdl
```

`run_sdl.sh` verifies it without a display using SDL dummy video and a
fixed 4-frame proof sequence. It writes a real framebuffer capture
(`SDL_RenderReadPixels` to BMP, converted to PNG, 640x480) and checks the
exact markers, BMP size/magic and PNG SHA-256:

```
OLIVE_SDL_TEST 6 6 0
```

Both the repository compiler and the clang fallback produce identical
output. Generated files stay under `out/` and are not committed.

## Three extra easy examples

`examples/` contains three small, self-contained olive.c examples that use
only the single-header renderer (no vc.c, no assets):

- `lines_demo.cp` - line grid, nested rectangles and circles.
- `text_demo.cp` - the built-in 6x6 bitmap font at several glyph sizes.
- `squish_demo.cp` - nested gradient triangles and translucent circles.

Each writes a deterministic 320x240 binary PPM under `out/` and prints its
byte count and FNV-1a64. Verify all three with `run_examples.sh` (prints
`OLIVE_EXAMPLES 12 12 0`). It builds with the C+ compiler (`CPLUS_BIN`
override) and falls back to clang; both produce byte-identical frames.

## Screenshots (real framebuffer captures)

These are the actual 2D frames produced by the demos above (not transcripts):

![Still frame](../../docs/screenshots/olive-demo/frame.png)

![Lines](../../docs/screenshots/olive-demo/lines.png)

![Text](../../docs/screenshots/olive-demo/text.png)

![Squish](../../docs/screenshots/olive-demo/squish.png)

![Interactive SDL3 framebuffer](../../docs/screenshots/olive-demo/olive_sdl_view.png)

## Works with prebuilt C libraries

The Olive demos link against the vendored single-header C renderer and, for
the interactive demo, the system SDL3 C library. Both static and dynamic C
library forms work: the C+ driver passes library flags to the backend linker
without lowering libraries as C+ source, so an already-compiled C ABI
library is used as-is.

## Exact commands (from repository root)

Prerequisite: olive.c is vendored in `stdlib/` (no external C library). The
interactive SDL demo links the system SDL3 from Homebrew.

```sh
export PATH=/usr/bin:/bin:/usr/sbin:/sbin:/opt/homebrew/bin:$PATH
unset SDKROOT
C=build/c+

# Still-frame demo (plain C renderer, built through c+ --legacy-c):
$C apps-desktop/olive-demo/triangle_demo.c \
  --legacy-c --sanitize=none -std=c11 \
  -Iapps-desktop/olive-demo -o /tmp/olive_still
/tmp/olive_still   # writes out/frame.ppm when run from the demo dir

# Interactive SDL3 demo:
$C apps-desktop/olive-demo/olive_sdl_demo.c \
  --legacy-c --sanitize=none -std=c11 \
  -Iapps-desktop/olive-demo -I/opt/homebrew/include \
  -o /tmp/olive_sdl -- -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib \
  -lSDL3 -framework Cocoa -framework OpenGL -framework GLUT \
  -framework CoreVideo -framework IOKit -framework QuartzCore
GUI_PROOF=1 /tmp/olive_sdl   # real framebuffer proof
/tmp/olive_sdl               # real interactive window

# Run all Olive demos with verification:
./build.sh && ./bin/triangle_demo           # OLIVE_DEMO PASS
./build.sh && SDL_VIDEODRIVER=dummy OLIVE_SDL_PROOF=1 ./bin/olive_sdl_demo       # OLIVE_SDL_TEST 6 6 0
python3 -m unittest tests/olive-demo/test_olive_demo.py -v  # OLIVE_EXAMPLES 12 12 0
```

The three extra examples (`lines`, `text`, `squish`) compile the same way as
`triangle_demo.cp` from `apps-desktop/olive-demo/examples/`.
