# crow-flock tests

Builds `games-3d/crow-flock` (if needed) and runs the real binary: `--selftest`,
deterministic `--frames` runs, PPM frame dump, grid-vs-naive benchmark sanity,
and a WebAssembly check that instantiates `bin/flock.wasm` in Node and compares
its state hash, pair-check count and arena usage with the native binary.

```sh
python3 -m unittest discover -s tests/crow-flock -v
```
