# voxel-runner

3D endless cyber-highway runner in Modern C+: steer a hovering craft across
three lanes on a neon synthwave highway, dodge tall crimson monoliths, jump low
amber barriers, and grab bobbing golden energy cubes for +100 while speed ramps
from 19 to 42 m/s. Rendered on the GPU with OpenGL 3.3 core shaders (directional
+ hemisphere lighting, distance fog) from one batched indexed draw per frame.

Faithful port of Goose's [`voxel_runner`](https://github.com/haseeb-heaven/awesome-goose/blob/main/src/games3d/voxel_runner/voxel_runner.goose)
(MIT): lane interpolation, jump gravity, collision thresholds, pickup scoring,
speed ramp, splitmix64 spawn timing, box-mesh geometry and the shader lighting /
fog constants are taken directly from the Goose source. The deterministic demo
reproduces Goose's own screenshot state (SCORE 138, DIST 38m at frame 120).

▶ **[Play voxel-runner in the browser](https://haseeb-heaven.github.io/awesome-c-plus/index.html?app=voxel-runner)**

![voxel-runner gameplay](../../docs/screenshots/voxel-runner/gameplay.png)

| Target | Build | Run |
| --- | --- | --- |
| Native (SDL3 + OpenGL 3.3 window) | `./build.sh` | `./bin/voxel-runner` |
| WebAssembly | `../web/build-wasm.sh voxel-runner` | `../web/index.html?app=voxel-runner` |
| Windows | `./build.ps1` (`SDL3_DIR` required; not run on Windows here) | `bin\voxel-runner.exe` |

Requires SDL3 (`brew install sdl3`; Linux: `apt-get install libsdl3-dev libgl1-mesa-dev`)
and an OpenGL 3.3-capable driver (macOS uses the OpenGL framework, deprecated by
Apple but present on every Mac).

## Controls

| Key | Action |
| --- | --- |
| `A` / `D` or `Left` / `Right` | switch lane |
| `Space` / `W` / `Up` | jump (restarts after a crash) |
| `R` | restart run (keeps best score) |
| `Esc` | quit |

## Rendering

The code is Modern C+ throughout: C+ classes with member functions and
deterministic `drop()` cleanup, C+ managed allocations (`cplus_alloc_array` /
`cplus_release`) for the mesh and HUD buffers, and the C+ stdlib (`<cplus/...>`)
for the selftest outcome vector. SDL3 stays behind the thin window/GL/audio
calls in `src/main.cp`.

- `src/game.hp` — `Vec3` / `Vec2` / `Color4` / `Vertex3D` geometry, `Rng`
  (splitmix64), `RoadObject`, the `RunnerGame` rules, the `Mesh` box-batch
  builder and `Mat4` (glm-compatible perspective/look-at camera math).
- `src/main.cp` — `GlProgram`, `Sfx`, `FramePixels`, `App` (SDL3 window/input,
  OpenGL 3.3 core pipeline with the Goose vertex/fragment shaders, one
  VBO/IBO batch upload + `glDrawElements` for the whole scene, procedural
  pickup/jump tones over an SDL3 audio stream), `Selftest` and `Session`.
- `src/hud.hp` — `Hud`: RGBA HUD raster (5×7 bitmap font) uploaded as an
  alpha-blended full-screen overlay: `SCORE`, `DIST`, `SPEED`, `BEST` and the
  crash banner.
- `wasm/voxel_runner_core.cp` — `VrVert` + `SoftRenderer` software rasteriser
  shared by the WebAssembly build.

The Goose original draws its HUD with Nuklear + embedded Roboto and plays SFX
through Goose's audio module; this port keeps the same layout, colours, and
procedural tones with a self-contained bitmap font and SDL3 audio stream.

## Headless modes

```sh
./bin/voxel-runner --test                         # 11 deterministic checks (rules, rng, mesh)
./bin/voxel-runner --bench 3600                   # scripted demo benchmark (JSON row)
./bin/voxel-runner --demo --frames 120 \
    --screenshot out.ppm --size 1920x1200         # headless PPM capture (alias --shot)
```

The hidden SDL3 window still creates a real OpenGL 3.3 context, so `--bench`
and `--screenshot` exercise the full GPU pipeline without showing a window.

## Tests

```sh
python3 -m unittest tests/voxel-runner/test_voxel_runner.py -v
```

End-to-end tests build the binary if needed and cover the selftest, benchmark JSON,
deterministic frame hashes, the Goose-equivalent demo state, PPM capture at custom
sizes, HUD pixels and the macOS release binary (`dist/voxel-runner-macos-arm64`).

## Benchmark

| Frames | ms / frame | Frames per second | Frame hash | Score | Vertices | Indices |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 300 | 0.887 | 1128.0 | `7b334814` | 301 | 2496 | 3744 |
| 900 | 0.894 | 1118.2 | `fd260856` | 1145 | 2256 | 3384 |
| 1800 | 0.882 | 1134.2 | `792dbc3d` | 2048 | 2112 | 3168 |
| 3600 | 0.898 | 1113.4 | `dd5dd46c` | 3307 | 2112 | 3168 |

Measured on an Apple Silicon MacBook Pro (macOS, arm64) with the release binary,
960×600 hidden window, vsync off. Full numbers and method in
[benchmarks/voxel-runner/results.md](../../benchmarks/voxel-runner/results.md)
(reproduce with `python3 benchmarks/voxel-runner/bench.py`).
