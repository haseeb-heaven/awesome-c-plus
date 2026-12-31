# calculator

Modern C+ desktop port of the Goose GUI calculator
(`awesome-goose/src/gui/calculator/calculator.goose`). A responsive grid
calculator rendered into an SDL3 window with a HiDPI canvas, colour-coded
buttons, full mouse + keyboard input, chained arithmetic, `%`, `+/-`,
backspace, and division-by-zero error recovery.

![calculator window showing 128 * 4 = 512](../../docs/screenshots/calculator/calculator.png)

## Features

- **Responsive grid layout** — the display card takes the top 24% of the
  window and the 4×5 button grid fills the rest; everything rescales when the
  window is resized and is drawn at the display's native pixel density
  (SDL3 `HIGH_PIXEL_DENSITY` + renderer scale).
- **Colour-coded dark slate theme** — slate digits, blue-grey utilities,
  crimson `C`/`CE`, amber operators, emerald `=`, rounded 10 px buttons with a
  subtle border, dark display card with muted expression and large result.
- **Chained arithmetic** — `+ - * /` evaluate left-to-right as you press the
  next operator (`2 + 30 - 5 = 27`), with the running expression shown above
  the display (`7 + 8 =`).
- **Decimals, `%`, `+/-`, backspace** — same state machine as the Goose
  original (`digits` buffer + decimal scale), 18-digit input cap.
- **Division-by-zero recovery** — shows `Error` in red with the offending
  expression (`9 / 0 =`), while `CE` clears the error and keeps going.
- **Mouse + keyboard** — click any button, or type `0-9 . + - * / = % C`
  (`x`/`X` also multiply), `Enter`/`=` evaluates, `Backspace` deletes,
  `Esc` quits.
- **Headless modes** — `--selftest`, `--demo`, `--shot FILE`, `--script FILE`,
  `--bench N` drive the real binary without a window (used by the tests).

## Build and run

Requires the C+ compiler (0.4.0-alpha), SDL3 (`brew install sdl3` on macOS,
`apt-get install libsdl3-dev` on Linux) and `clang` (for the vendored
stb_truetype/stb_image_write object shipped with the C+ SDK).

```sh
./build.sh                  # -> bin/calculator (+ dist/calculator-macos-arm64)
./bin/calculator            # opens the SDL3 window
./bin/calculator --demo     # starts with 128 * 4 = 512 on the display
```

On Windows, build under WSL2 with `bash apps/calculator/build.sh` (see
`build.ps1` for the reason and steps).

| Flag | Purpose |
| --- | --- |
| `--selftest` | run the 12 arithmetic/state checks and exit |
| `--demo` | preload `128 * 4 = 512` |
| `--frames N` | render N frames then exit |
| `--shot FILE` | save the final frame as PNG |
| `--script FILE` | replay real input events from a script (`click x y`, `key enter`, `type 12*4`, `run state`, `shot f.png`, ...) |
| `--bench N` | render N frames with vsync off and print a JSON timing row |
| `--help` | list flags |

### Scripted session example

```text
click 52.5 229.5      # 7
click 307.5 366.9     # +
click 137.5 229.5     # 8
click 307.5 435.6     # =
wait 2
run state             # STATE {"display":"15","expr":"7 + 8 =","current":15,"error":false}
shot /tmp/calc.png
```

## Browser (WebAssembly)

The same `src/main.cp` and shared `apps/common/cui.hp` toolkit also compile to
`web/wasm/calculator.wasm` with `web/build-wasm.sh calculator`: the lowered C runs
against the wasm SDL3 shim (`web/wasm_shim/sdl3inc/SDL3/SDL.h` +
`sdl3_wasm.c`), which paints the renderer into an RGBA framebuffer and feeds it
pointer/keyboard/text events; the embedded Barlow font replaces the system
font files. The wrapper `wasm/calculator_wasm.c` renames `main()` away, reuses
the arithmetic state machine and 4×5 button grid,
and exports `cp_init/cp_frame/cp_pointer/cp_key/cp_text/cp_sound/cp_state`.
`web/cui.js` blits the framebuffer to a canvas and forwards mouse clicks on the buttons, typing an expression, Enter and Backspace; cp_state() reports the display, expression and error flag.

Play in browser: https://haseeb-heaven.github.io/awesome-c-plus/?app=calculator
(or open `web/index.html?app=calculator` locally). Verified headlessly by
`node tests/wasm/smoke.mjs` and in real Chrome by
`node tests/wasm/cui_browser.mjs`.

## Tests

```sh
python3 -m unittest discover -s tests/calculator -v
```

12 tests cover `--selftest`, help, scripted mouse arithmetic, divide-by-zero
and CE recovery, keyboard typing/percent/backspace, sign + decimal clicks,
clear, PNG screenshot pixel checks (size, button colours), the JSON benchmark
row and the dist binary. See `tests/calculator/README.md`.

## Benchmark

Measured on an Apple Silicon MacBook Pro (arm64, macOS) with the release
binary, headless (`SDL_VIDEO_DRIVER=dummy`, vsync off) via
`python3 benchmarks/calculator/bench.py`:

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 73.7 ms | 0.614 ms | 1629 |
| 300 | 185.7 ms | 0.619 ms | 1616 |
| 600 | 339.7 ms | 0.566 ms | 1767 |

About 0.6 ms per software-drawn frame, 284 KB release binary. The Goose
original has no comparable headless benchmark, so no external baseline is
quoted. Details in `benchmarks/calculator/results.md`.

## Port notes

The arithmetic state machine is a `Calculator` class whose methods (`digit`,
`dot`, `backspace`, `sign`, `percent`, `op`, `equals`, `ce`, `clear_all`)
port the Goose functions with the same fields and edge cases, and the
`CalculatorApp` class owns the state plus the `ui()` frame
(leading-zero handling, fresh-input semantics, negative-zero normalisation,
18-character cap). The Goose `gfx + ui` immediate-mode widgets are replaced by
the shared Modern C+ `apps/common/cui.hp` toolkit (SDL3 renderer, stb_truetype
glyph atlas, rounded rects, hover/pressed button states talked to by the same
mouse/keyboard events).

## Screenshot

![calculator after 128 * 4 = 512](../../docs/screenshots/calculator/calculator.png)
