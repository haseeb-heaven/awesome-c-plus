# maze-3d tests

```sh
python3 -m unittest tests/maze-3d/test_maze_3d.py -v
```

Builds `bin/maze-3d` via the project build script and runs the deterministic
`RAYLIB_PROOF=1` mode, asserting the `MAZE3D_GUI` proof line.
