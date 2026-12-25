# maze-3d — first-person 3D maze game in C+ (raylib)

A small first-person walk through a textured maze with an exit cube, built
with raylib and the C+ standard library (`stdlib/io.hp`).

![Maze 3D](../../docs/screenshots/maze-3d/maze3d_gui.png)

## Build and run

```sh
./build.sh                      # -> bin/maze-3d (requires raylib via pkg-config)
./bin/maze-3d                   # interactive window
RAYLIB_PROOF=1 ./bin/maze-3d    # deterministic proof mode
```

The proof line is `MAZE3D_GUI ... won=1`.

## Tests and benchmark

```sh
python3 -m unittest tests/maze-3d/test_maze_3d.py -v
```

The proof needs a GPU/OpenGL 3.2 context; on headless runners the test reports
an explicit skip instead of a false pass.
