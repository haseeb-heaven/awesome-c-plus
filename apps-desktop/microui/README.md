# Real microui GUI: calculator + notes

A genuine immediate-mode GUI app using the real [microui](https://github.com/rxi/microui)
library with a custom SDL3 renderer. The vendored library (`microui.c/.h`) is
upstream MIT-licensed code; see `UPSTREAM_README.md` and `LICENSE`.

![Real microui GUI](../../docs/screenshots/microui/microui.png)

![C+ calculator](../../docs/screenshots/microui/calculator.png)

## Demos included

- **Calculator** — working 4-function calculator (buttons, display, C/=).
  `calculator.cp` is the standalone calculator: dark macOS-style keypad
  (`C +/- % / | 7 8 9 * | 4 5 6 - | 1 2 3 + | < 0 . =`), default and
  parameterized constructors, access sections and out-of-line methods.
- **Notes** — editable text box with sample content.
- **Demo window** — buttons and labels proving the immediate-mode event path.

## Design

- `microui_app.cp` — modern C+ app (class-based state), compiled with `--default`.
- `microui_backend.c` + `microui_api.h` — plain-C ABI wrapper around microui
  and SDL3, so the C+ analyser never parses third-party UI headers.
- `mu_font.h` — 6x6 bitmap font reused from the Olive demo (MIT upstream).

This is the same supported pattern as the Nuklear demo: prebuilt C libraries
are linked as-is through a C ABI boundary; no C ABI layout is changed.

## Run

```sh
./build.sh
# MICROUI_TEST 6 6 0
```

Without `UI_PROOF`, a real 800x600 desktop window opens with all three panels.

## Exact commands (from repository root)

Prerequisites: microui is vendored in `stdlib/microui/` with its SDL3
backend; SDL3 comes from Homebrew. The C sources are compiled once.

```sh
export PATH=/usr/bin:/bin:/usr/sbin:/sbin:/opt/homebrew/bin:$PATH
unset SDKROOT
C=build/c+
OUT=$(mktemp -d)

$C --legacy-c --sanitize=none -std=c11 -I. -Istdlib/microui -I/opt/homebrew/include -c \
  stdlib/microui/microui.c -o "$OUT/microui.o"
$C --legacy-c --sanitize=none -std=c11 -I. -Istdlib/microui -I/opt/homebrew/include -c \
  stdlib/microui/microui_sdl3_backend.c -o "$OUT/backend.o"

$C apps-desktop/microui/src/microui_app.cp --default --sanitize=none \
  -I. -Istdlib/microui -o "$OUT/app" -- "$OUT/microui.o" "$OUT/backend.o" \
  -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 \
  -framework Cocoa -framework OpenGL -framework GLUT \
  -framework CoreVideo -framework IOKit -framework QuartzCore

UI_PROOF=1 "$OUT/app"   # deterministic framebuffer BMP
"$OUT/app"              # real interactive window (calculator + notes)
./build.sh && UI_PROOF=1 SDL_VIDEODRIVER=dummy ./bin/microui
```

The C+ app includes only `stdlib/gfx_microui.hp`, so the safety analyser
never parses third-party UI headers.
