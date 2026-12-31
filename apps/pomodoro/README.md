# pomodoro

Modern C+ desktop port of the Goose focus timer & stopwatch
(`awesome-goose/src/gui/pomodoro/pomodoro.goose`). Four modes, an
anti-aliased canvas progress ring, a session tracker and a synthesized
completion chime, all rendered into an SDL3 window with HiDPI scaling.

![pomodoro window: Focus mode, 18:42 remaining, red progress ring, 2 sessions](../../docs/screenshots/pomodoro/pomodoro.png)

## Features

- **Four modes** — Deep Focus (25:00), Short Break (05:00), Long Break
  (15:00) and Stopwatch, chosen from the tab row or cycled with **Next Mode**.
- **Progress ring** — a background disc with a dark track ring and an accent
  arc drawn from 12 o'clock clockwise: elapsed fraction while counting down,
  `fract(elapsed / 60)` for the stopwatch. Accent colour follows the mode
  (red focus, green short break, blue long break, yellow stopwatch).
- **Session tracker** — each completed focus session increments the counter;
  the 4th focus session automatically moves to the Long Break, breaks return
  to Focus (the Goose `tick_timer` state machine).
- **Timer controls** — `Start`/`Pause` (emerald when paused, amber while
  running), `Reset`, `+1 Min` (extends both remaining and duration) and
  `Next Mode`. Keyboard: `Space` toggles running, `R` resets, `Esc` quits.
- **Synthesized chime** — the completion sound from the Goose original
  (sum of 523.25 Hz, 659.25 Hz and 783.99 Hz sines with a squared decay
  envelope, 24,000 samples at 48 kHz) is synthesized in C+ and pushed to an
  SDL3 audio stream when a session finishes in a real window. Headless and
  scripted runs stay silent; `--mute` disables it explicitly.
- **HiDPI** — window created with `HIGH_PIXEL_DENSITY`, renderer scale =
  pixels / logical points, everything drawn in logical coordinates.

## Build and run

Requires the C+ compiler (0.4.0-alpha), SDL3 (`brew install sdl3` on macOS,
`apt-get install libsdl3-dev` on Linux) and `clang` (for the vendored stb
object shipped with the C+ SDK).

```sh
./build.sh                  # -> bin/pomodoro (+ dist/pomodoro-macos-arm64)
./bin/pomodoro              # opens the SDL3 window
./bin/pomodoro --demo       # 18:42 focus, running, 2 sessions
```

On Windows, build under WSL2 with `bash apps/pomodoro/build.sh` (see
`build.ps1`).

| Flag | Purpose |
| --- | --- |
| `--selftest` | run the 10 timer/format/chime checks and exit |
| `--demo` | start at 18:42 focus with 2 sessions |
| `--mute` | never open the audio device |
| `--frames N` | render N frames then exit |
| `--shot FILE` | save the final frame as PNG |
| `--script FILE` | replay real input events from a script |
| `--bench N` | render N frames with vsync off and print a JSON timing row |

### Scripted session example

```text
click 160.5 32        # Short Break tab
click 111 436         # Start
wait 4
run state             # STATE {"mode":"SHORT BREAK","time":"04:5x","running":true,...}
shot /tmp/pomo.png
```

## Browser (WebAssembly)

The same `src/main.cp` and shared `apps/common/cui.hp` toolkit also compile to
`web/wasm/pomodoro.wasm` with `web/build-wasm.sh pomodoro`: the lowered C runs
against the wasm SDL3 shim (`web/wasm_shim/sdl3inc/SDL3/SDL.h` +
`sdl3_wasm.c`), which paints the renderer into an RGBA framebuffer and feeds it
pointer/keyboard/text events; the embedded Barlow font replaces the system
font files. The wrapper `wasm/pomodoro_wasm.c` renames `main()` away, reuses
the timer state machine, progress ring, mode tabs and buttons,
and exports `cp_init/cp_frame/cp_pointer/cp_key/cp_text/cp_sound/cp_state`.
`web/cui.js` blits the framebuffer to a canvas and forwards mouse clicks, Space (start/pause) and R (reset); the completion chime becomes a cp_sound() event played through WebAudio.

Play in browser: https://haseeb-heaven.github.io/awesome-c-plus/?app=pomodoro
(or open `web/index.html?app=pomodoro` locally). Verified headlessly by
`node tests/wasm/smoke.mjs` and in real Chrome by
`node tests/wasm/cui_browser.mjs`.

## Tests

```sh
python3 -m unittest discover -s tests/pomodoro -v
```

10 tests cover the internal selftest, help, mode switching through real clicks,
start/pause tick/reset, `+1 Min` and `Next Mode`, Space/R shortcuts, PNG
screenshots (focus red ring and stopwatch yellow accent), the JSON benchmark
row and the dist binary. See `tests/pomodoro/README.md`.

## Benchmark

Measured on an Apple Silicon MacBook Pro (arm64, macOS) with the release
binary, headless (`SDL_VIDEO_DRIVER=dummy`, vsync off) via
`python3 benchmarks/pomodoro/bench.py`:

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 65.3 ms | 0.544 ms | 1837 |
| 300 | 201.7 ms | 0.672 ms | 1488 |
| 600 | 362.9 ms | 0.605 ms | 1653 |

About 0.6 ms per frame including the two anti-aliased ring sweeps and the
24,000-sample chime buffer at load time; 284 KB release binary. The Goose
original has no comparable headless benchmark, so no external baseline is
quoted. Details in `benchmarks/pomodoro/results.md`.

## Port notes

The `PomodoroTimer` class (`set_mode`, `reset_timer`, `add_minute`, `tick`,
`fmt_mmss`, `mode_name`) mirrors the Goose timer state machine one-to-one, the
`Chime` class synthesizes and streams the completion chord, and the
`PomodoroApp` class owns the timer, the chime and the `ui()` frame. The Goose
`ui::stroke_circle/stroke_arc` ring is drawn with the shared `cui.hp` arc
helper (thick quads with round joins), and the `audio` import maps to SDL3's
audio stream API (`SDL_OpenAudioDeviceStream` + `SDL_PutAudioStreamData`).
