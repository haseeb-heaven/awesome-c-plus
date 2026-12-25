# raylib-cplus tests

Builds `games-3d/raylib-cplus` (if needed) and drives the real binary:
`--selftest`, headless 8080 PPM dump, sequencer WAV (header + PCM stats) and
Mandelbrot PPM (dimensions, palette, escape counts, determinism).

```sh
python3 -m unittest discover -s tests/raylib-cplus -v
```
