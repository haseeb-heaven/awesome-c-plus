# Retro Maze 3D (C+ port)

`retro_maze_3d.cp` is a Modern C+ (Safe mode) build of `retro_maze_3d.c`
from [raysan5/raylib-games](https://github.com/raysan5/raylib-games) (zlib,
Ramon Santamaria / raysan5), a complete first-person 3D maze game made for
the Global Game Jam 2021 with raylib.

It is a single-file game: one translation unit, no generated runtime C, and
it builds with zero C+ diagnostics under
`c+ retro_maze_3d.cp --default --sanitize=none -std=c99`.

## Game

- First-person 3D maze exploration with a minimap and a GameBoy-green palette.
- Menu, gameplay, pause and ending screens, plus sound effects and music.
- Textures, font and audio live in `resources/` next to the source; the
  runner starts the game in this directory so they load.

## Build and run

```sh
./build.sh && RAYLIB_PROOF=1 ./bin/retro-maze-3d
```

The runner resolves raylib through `pkg-config` (or the system raylib) and
links the macOS frameworks (Cocoa, OpenGL, CoreVideo, IOKit, QuartzCore,
GLUT).

## License

The game and its assets are covered by the per-game `LICENSE` file in this
directory (zlib license, Ramon Santamaria).
