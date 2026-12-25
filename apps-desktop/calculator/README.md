# calculator — CLI, ANSI TUI and Nuklear GUI calculator in C+

A small expression calculator with three front-ends and one shared pure-C+
engine (`calculator_engine.hp`):

| Target | Kind | C+ libraries exercised | Proof line |
| --- | --- | --- | --- |
| `calculator_cli` | CLI | `stdlib/io.hp`, `stdlib/string.hp` | `CALCULATOR_CLI ... ok=2` |
| `calculator_tui` | ANSI TUI | `stdlib/io.hp`, `stdlib/string.hp` | `CALCULATOR_TUI ... ok=2` |
| `calculator_gui` | Nuklear GUI | `stdlib/gui.hp`, `stdlib/audio.hp`, `stdlib/gfx_sdl3.hp` | `CALCULATOR_GUI ... result=14` |

![calculator GUI](../../docs/screenshots/calculator/calculator_gui.png)

## Build

```sh
./build.sh              # builds bin/calculator_cli, bin/calculator_tui and (with SDL3) bin/calculator_gui
```

Requires the C+ compiler (`c+` 0.3.3-alpha) on PATH or at
`~/.capy/work/cplus-sdk/bin/c+`, plus SDL3 for the GUI target. Third-party
implementation objects (stb, miniaudio, Nuklear) come from the C+ SDK's
`third_party/` sources and are compiled once with clang.

## Run

```sh
./bin/calculator_cli
./bin/calculator_tui
SDL_VIDEODRIVER=dummy GUI_PROOF=1 ./bin/calculator_gui   # deterministic proof run
```

## Tests and benchmark

```sh
python3 -m unittest tests/calculator/test_calculator.py -v
python3 benchmarks/calculator/bench.py
```

Licences for the third-party libraries are listed in `THIRD_PARTY.md`.
