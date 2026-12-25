# retro-maze-3d tests

```sh
python3 -m unittest tests/retro-maze-3d/test_retro_maze_3d.py -v
```

Builds `bin/retro-maze-3d` via the project build script and runs
`RAYLIB_PROOF=1` from the project folder (so `resources/` resolves), checking
the `RETRO_MAZE_3D` proof line and the captured PNG.
