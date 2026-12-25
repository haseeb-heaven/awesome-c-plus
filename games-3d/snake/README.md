# snake — SDL3 Snake game in C+

A 2D Snake game built on SDL3 with audio, drawn with `stdlib/gfx_sdl3.hp`
and driven through `stdlib/input.hp` and `stdlib/audio.hp`. The shared
`gui_common.hp` helper provides the proof mode, WAV tone writer and input
glue.

![Snake](../../docs/screenshots/snake/snake_gui.png)

## Build and run

```sh
./build.sh                      # -> bin/snake (requires SDL3)
./bin/snake                     # interactive window
SDL_VIDEODRIVER=dummy GUI_PROOF=1 ./bin/snake   # deterministic proof mode
```

The proof line is `SNAKE_GUI ... score=4`.

## Tests and benchmark

```sh
python3 -m unittest tests/snake/test_snake.py -v
python3 benchmarks/snake/bench.py
```

Third-party licences: `THIRD_PARTY.md`.
