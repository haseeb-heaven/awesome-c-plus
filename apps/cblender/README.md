# cblender — 3D modelling and rendering studio in Modern C+

`cblender` is a real 3D editor and renderer in one native binary: build meshes
from primitives, edit them in vertex/face edit mode (extrude, bevel, chamfer,
move / scale / rotate, delete), shade them with materials and lights, orbit a
camera in a shaded or wireframe software viewport, then ray-trace the scene to
PNG with shadows and anti-aliasing. Scenes round-trip through a readable JSON
format and OBJ; everything is undoable.

It ships as an **SDL3 desktop editor** (`cblender` / `cblender gui`) and a
**headless CLI** (`render`, `viewport`, `script`, `info`, `export-obj`,
`import-obj`, `bench`, `--selftest`) that drives the same core.

| Editor (object mode) | Edit mode: pick face, extrude, bevel |
| --- | --- |
| ![cblender editor](../../docs/screenshots/cblender/cblender-editor.png) | ![cblender edit mode](../../docs/screenshots/cblender/cblender-edit-mode.png) |
| **Wireframe viewport** | **Ray-traced still (960×720, 2×2 AA, shadows)** |
| ![cblender wireframe](../../docs/screenshots/cblender/cblender-wireframe.png) | ![cblender render preview](../../docs/screenshots/cblender/cblender-render-preview.png) |

The ray-traced still itself (written by the editor with `P`):

![cblender render](../../docs/screenshots/cblender/cblender-render.png)

## What it does

- **Primitives** — cube, plane (subdividable), UV sphere, cylinder, cone, torus.
  Every closed primitive is watertight, consistently oriented, and its volume
  matches the analytic value (checked in `--selftest` and the tests).
- **Edit mode** — click a face in the viewport to pick it, then:
  - **Extrude** (`E`): extrude the selected face region along the face normal
    (duplicates the region's vertices, rewires the faces, bridges every
    boundary edge with a quad).
  - **Bevel** (`F`): inset the selected face(s) by a thickness and raise them by
    a depth, bridging the rings with a rim of quads (rounded-box style bevels).
  - **Chamfer** (`V`): cut the corners of the selection off at a fraction of
    each edge and close the hole with a cap face; adjacent corners are welded
    so the mesh stays closed.
  - **Move / scale / rotate selection**, **delete faces** (`X`), with vertex
    handles shown as dots and selected faces tinted in the viewport.
- **Transforms** — per-object position, XYZ Euler rotation (degrees) and
  scale, applied in TRS order; camera orbit / pan / zoom; object and face
  picking by ray casting.
- **Materials** — albedo, specular strength, shininess and emission per
  material; per-object assignment, smooth or flat shading per object.
- **Lights** — directional suns and point lights with colour and intensity;
  hard shadows in the ray tracer.
- **Scene graph** — a fixed scene of up to 32 objects, 32 materials, 16 lights
  with a perspective camera; full JSON persistence (`save`/`load`).
- **Software rasterizer viewport** — z-buffered triangles, near-plane clipping,
  perspective-correct interpolation of world position and normals, per-pixel
  Phong shading, ground grid with coloured X/Z axes, shaded / wireframe /
  shaded+wireframe modes, selection outline, edit-mode topology overlay.
- **BVH ray tracer** — median-split bounding volume hierarchy over world-space
  triangles, primary rays with stratified 1×1…4×4 anti-aliasing, shadow rays,
  interpolated smooth normals, gradient sky, 8-bit RGB PNG output.
- **OBJ I/O** — import `v` / `vn` / `vt` / `f` (1-based and negative indices,
  `v/vt/vn` and `v//vn` forms, n-gons up to 16 corners, larger polygons are
  fan-triangulated) and export the scene in world space with per-vertex normals.
- **Undo / redo** — 48 deep-cloned scene snapshots; every edit, transform,
  material, light, camera and load is undoable (redo cleared by a new edit).
- **Headless scripting** — `.cbs` files run the whole editor pipeline
  (modelling + rendering) without a window; `samples/model.cbs` builds and
  renders the still life below.

| `samples/model.cbs` — ray traced | …and its raster viewport |
| --- | --- |
| ![model still](../../docs/screenshots/cblender/cblender-model-still.png) | ![model view](../../docs/screenshots/cblender/cblender-model-view.png) |

## Why C+

The core is a dense numeric kernel: per-pixel shading over a z-buffer, ray /
triangle intersections and bounding-box traversal, plus geometry edits that
rewire polygon arrays. C+ gives C's structs, `float` arrays and direct memory
layout at full `-O2` speed while its default safe mode checks every index and
pointer access at run time, and its ownership analysis verified the mesh and
scene allocators at compile time. The whole application (core, JSON reader,
OBJ I/O, PNG writer, CLI, script runner, SDL3 GUI) is **Modern C+ only** — no
`--legacy-c`, no C++ compiler, no third-party rendering library.

## Source layout

| File | Role |
| --- | --- |
| `src/cb_math.hp` | `Vec3`, `Mat4` (TRS, look-at pieces, normal matrix), rays, ray/triangle |
| `src/cb_mesh.hp` | polygon mesh, primitives, normals, volume / area / manifold checks, extrude, bevel, chamfer, weld, compact, OBJ import |
| `src/cb_scene.hp` | scene graph: objects, materials, lights, camera, bounds, picking, OBJ export, built-in studio scene |
| `src/cb_scene_io.hp` | scene ⇄ JSON (validating loader, strict error messages), file helpers |
| `src/cb_json.hp` | self-contained JSON parser / writer buffer |
| `src/cb_undo.hp` | undo / redo snapshot ring |
| `src/cb_render.hp` | software rasterizer viewport, BVH ray tracer, PNG writer (zlib) |
| `src/cb_gui.hp` | SDL3 editor: window, viewport texture, sidebar, HUD, input |
| `src/main.cp` | CLI, `.cbs` script interpreter, `--selftest`, `bench` |

## Build

Requires the C+ compiler (v0.4.0-alpha), SDL3 and zlib.

```sh
# macOS (Homebrew)
brew install sdl3
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
cd apps/cblender
./build.sh                      # -> bin/cblender and dist/cblender-macos-arm64

# Linux
sudo apt-get install libsdl3-dev zlib1g-dev
./build.sh                      # -> bin/cblender and dist/cblender-linux-x86_64
```

`build.sh` uses `pkg-config sdl3` when available, otherwise `/opt/homebrew`
SDL3, and honours `CPLUS_BIN=/path/to/c+`. Windows: `build.ps1` documents the
requirements (SDL3 devel + zlib + a Windows C+ compiler, which is not published
for v0.4.0-alpha yet); the headless commands are portable C+.

## Usage — the editor

```sh
./bin/cblender                          # editor with the built-in studio scene
./bin/cblender gui --scene my.json      # editor with a saved scene
./bin/cblender gui --out-dir /tmp/out   # where P / O / Cmd+S write their files
./bin/cblender gui --frames 3           # render 3 frames headlessly, then exit
```

| Input | Action |
| --- | --- |
| left drag / right drag / wheel | orbit / pan / zoom the camera |
| click | pick an object (object mode) or a face of the active object (edit mode) |
| `Tab` | toggle object ↔ edit mode |
| `W` / `G` | cycle viewport shaded → wireframe → shaded+wireframe / toggle grid |
| `A` `B` `N` `C` `M` | add cube / sphere / plane / cylinder / torus |
| `[` `]` `R` | previous / next object, cycle material |
| arrows, `PgUp` / `PgDn` | move the object (object mode) or the selection (edit mode) |
| `Q` / `E`, `+` / `-` | rotate the object around Y, scale the object |
| `E` `F` `V` `X` (edit mode) | extrude, bevel, chamfer, delete selected faces |
| `P` | ray-trace a 960×720 still (2×2 AA) to `cblender-render.png` and preview it (`V` returns) |
| `O` | export the scene to `cblender-export.obj` |
| `Cmd/Ctrl+S` | save the scene to `cblender-scene.json` |
| `Cmd/Ctrl+Z`, `Cmd/Ctrl+Shift+Z` (or `Ctrl+Y`) | undo / redo |
| `H`, `Esc` | key reference overlay, quit |

## Usage — headless CLI

```sh
cblender --help | --version | --selftest
cblender studio out.json                       # write the built-in studio scene
cblender info scene.json                       # objects, meshes, closedness, volumes, bounds, camera
cblender render scene.json out.png [--width 800] [--height 600] [--samples 1..4] [--no-bvh] [--raster]
cblender viewport scene.json out.png [--width 960] [--height 720] [--mode shaded|wire|both] [--no-grid]
cblender export-obj scene.json out.obj [--object Name]
cblender import-obj in.obj out.json [--name Name]
cblender script session.cbs
cblender bench [--iters N] [--width W] [--height H]
```

`info` prints one line per object:

```text
scene studio: 4 objects, 5 materials, 3 lights
  [0] Floor verts=4 faces=1 closed=0 oriented=0 pos=(0.000,0.000,0.000) ... material=slate volume=0.0000
  [1] Cube verts=8 faces=6 closed=1 oriented=1 pos=(-1.550,0.900,0.200) rot=(0.0,28.0,0.0) scale=(1.00,1.00,1.00) material=ember volume=5.8320
  [2] Sphere verts=482 faces=512 closed=1 oriented=1 pos=(0.250,0.950,1.350) ... material=teal volume=3.5340
  [3] Column verts=50 faces=72 closed=1 oriented=1 pos=(1.850,0.750,-0.550) ... material=sand volume=1.9683
```

## Usage — `.cbs` scripts

A script is one command per line, `#` starts a comment:

```text
new plane 12
color 0.24 0.26 0.30 0.05 8
new cube 1.8
color 0.86 0.27 0.18 0.45 64
move -1.1 0.9 0
rotate 0 24 0
face 4
bevel 0.24 0.12
face 4
extrude 0.5
new sphere 0.95 32 16
color 0.12 0.62 0.70 0.6 96
move 0.45 0.95 1.15
light dir -0.45 -1 -0.35 1 0.95 0.88 0.78
light point 4.5 3.5 4.5 0.45 0.6 1 1.4
camera 5.2 3.7 7.2 0.2 0.75 0.2 38
save model.json
export-obj model.obj
render model_still.png 800 600 2
viewport model_view.png 960 720 shaded
```

| Command | Effect |
| --- | --- |
| `new cube [size]` · `new sphere [r] [segs] [rings]` · `new plane [size] [segs]` · `new cylinder [r] [h] [segs]` · `new cone [r] [h] [segs]` · `new torus [R] [r] [segs] [ring-segs]` | add a primitive at the origin and select it |
| `select <index\|name>` · `name <text>` · `info` · `echo <text>` | selection and inspection |
| `move x y z` · `rotate x y z` · `scale x y z` | object transform (add / add degrees / multiply) |
| `color r g b [spec] [shin]` · `material <name>` · `smooth on\|off` | material assignment |
| `face i [i…]` · `verts i [i…]` · `clear` | selection |
| `extrude <dist>` · `bevel <thickness> <depth>` · `chamfer <fraction>` · `deletef` | geometry edits |
| `movev x y z` · `scalev x y z` · `rotatev x y z` | move / scale / rotate the selected vertices (or a selected face's corners) about their centroid |
| `camera px py pz tx ty tz fov` · `light dir x y z r g b i` · `light point x y z r g b i` · `ambient a` · `bg r g b` · `grid on\|off` | camera, lighting, background |
| `render <file> [w h [aa]] [ray\|raster]` · `viewport <file> [w h] [shaded\|wire\|both]` | PNG output |
| `export-obj <file> [object]` · `import-obj <file> [name]` · `save <file>` · `load <file>` | file I/O |
| `undo` · `redo` | history |

A failing command stops the script with `error: line N: <message>` and exit
code 1.

## Scene JSON

```json
{
  "name": "studio",
  "camera": { "pos": [4.8, 3.4, 6.4], "target": [0.1, 0.75, 0.15], "up": [0, 1, 0], "fov": 38 },
  "ambient": 0.09,
  "background": { "top": [44, 54, 82], "bottom": [13, 15, 22] },
  "materials": [ { "name": "ember", "albedo": [0.86, 0.27, 0.18], "specular": 0.45, "shininess": 64, "emission": 0 } ],
  "lights": [ { "type": "directional", "dir": [-0.39, -0.87, -0.3], "color": [1, 0.95, 0.88], "intensity": 0.72 } ],
  "objects": [ { "name": "Cube", "material": "ember", "pos": [-1.55, 0.9, 0.2], "rot": [0, 28, 0],
                 "scale": [1, 1, 1], "smooth": false, "visible": true,
                 "positions": [-0.9, -0.9, -0.9, "..."], "faces": [[4, 5, 6, 7], "..."] } ]
}
```

The loader validates everything (array shapes, face arity 3–16, index ranges,
material/light references, FOV 5–150°, capacity limits) and reports the first
problem instead of producing a broken scene.

## Feature and compatibility matrix

| Area | Status | Notes / honest gaps |
| --- | --- | --- |
| Primitives: cube, plane (subdivided), UV sphere, cylinder, cone, torus | ✅ | watertight, outward winding, analytic volumes verified |
| Object transforms (translate / Euler XYZ rotate / scale) | ✅ | rotation is about the object origin; no shear, no pivot override |
| Edit mode: face pick (ray cast), vertex handles, select-all-topology overlay | ✅ | single face or script-driven multi-face selection; no box/lasso selection, no edge selection |
| Extrude region | ✅ | per-face-normal offset for selected regions, side quads on boundary edges |
| Bevel | ✅ (faces) | inset + raise of selected faces; **no edge bevel / loop bevel** |
| Chamfer | ✅ (vertices) | cut corners at a fraction of each incident edge; limited to vertices with ≤ 16 incident faces (not sphere poles / cone apex), no per-edge chamfer widths |
| Subdivision surfaces, loop cuts, booleans, bridge, spin, mirror modifier | ❌ | not implemented |
| Materials (albedo, specular, shininess, emission, smooth/flat) | ✅ | no textures, no UVs in the scene format, no transparency / refraction / metallic workflow |
| Lights (directional + point, colour, intensity) | ✅ | hard shadows only — no area/spot lights, no soft shadows, no light objects in the viewport |
| Camera (perspective, FOV) | ✅ | no orthographic camera, depth of field or motion blur |
| Software rasterizer viewport | ✅ | shaded / wireframe / both, per-pixel Phong, grid, selection outline; CPU only, ~28 fps at 960×640 for the studio scene |
| Ray tracer | ✅ | BVH, 1×1–4×4 stratified AA, shadow rays, sky gradient; single bounce (no reflections, refractions, GI or volumetrics) |
| PNG output | ✅ | 8-bit RGB via zlib; no EXR/HDR, no alpha channel |
| OBJ import / export | ✅ | `v`, `vn`, `vt` (ignored), `f` with 1-based / negative indices, n-gons up to 16 corners (larger fan-triangulated); no MTL, no texture coordinates on export, one object per `o` group |
| Scene JSON | ✅ | full round-trip, validated loader |
| Undo / redo | ✅ | 48 snapshot levels; viewport navigation (orbit/pan/zoom) is not recorded |
| GUI editor (SDL3) | ✅ | keyboard + mouse; no text entry fields, no numeric drag handles, no multi-select, no menus — keys are listed in the `H` overlay |
| Headless CLI + `.cbs` scripts | ✅ | same core as the GUI |
| WebAssembly / browser build | ❌ | native SDL3 + zlib only |
| Platform: macOS arm64 | ✅ | built and tested on macOS 15 arm64 |
| Platform: Linux x86_64 | ⚠️ buildable | `build.sh` uses `pkg-config sdl3`; not run on this machine |
| Platform: Windows | ⚠️ documented | `build.ps1` needs a Windows C+ compiler (not published for v0.4.0-alpha) + SDL3 + zlib |

## Tests

```sh
cd apps/cblender && ./build.sh && cd ../..
python3 -m pytest -q tests/cblender          # 27 tests
scripts/test-all.sh cblender
```

27 tests across six classes: CLI (`--help`, `--version`, `--selftest` 18/18,
`studio`/`info`, bad arguments), `.cbs` script coverage of every command plus
14 negative scripts, OBJ round-trip + negatives, ray-traced PNG determinism and
colour assertions, BVH-vs-brute-force byte identity, shaded/wire/both viewport
modes, a golden-image regression (`tests/cblender/golden/ray_160x120.png`), a
full modelling session re-render check, a bench smoke test, and a live SDL3 GUI
test that presses real keys (`O`, `A`, `Cmd+S`, `P`, `Esc`). See
[tests/cblender/README.md](../../tests/cblender/README.md).

## Benchmark

Measured with `python3 benchmarks/cblender/bench.py --write` on this machine
(Apple Silicon MacBook Pro, macOS arm64, release binary). Full tables in
[benchmarks/cblender/results.md](../../benchmarks/cblender/results.md):

| What | Result |
| --- | --- |
| Scene | studio: 4 objects, 591 polygon faces, 1,070 triangles, 3 lights |
| Raster viewport, 960×640 (Phong per pixel, 3 lights) | **35 ms / frame** (28 fps) |
| Raster viewport, 1280×800 | **81 ms / frame** (12 fps) |
| Ray tracer, BVH, 480×320, 1 sample | **72 ms** (2.14M primary rays/s) |
| Ray tracer, brute force, same frame | 1,784 ms — **64× slower** than BVH |
| Ray tracer, BVH, 960×640, 2×2 AA (shadows) | **1.37 s** in the recorded run on the busy shared Mac (112 ms in an idle run) |
| CLI `render 800×600 --samples 2` end to end | **3.8 s** in the recorded run (2.2 s idle), including process start and PNG write |
| Extrude / bevel / chamfer one cube feature | **0.2–0.4 µs** |
| OBJ export / import, studio scene | 0.83 ms / 0.31 ms |
| Undo snapshot (deep clone of studio) | 4.8 µs |
| Pure-Python ray-triangle reference on the same scene | **≈ 2,300× slower** than the C+ BVH tracer (first hit only, no shading) |

## `--selftest`

18 headless checks with no files needed: primitive counts / closedness /
volumes, outward normals, TRS matrix, extrude / bevel / chamfer topology and
volumes, face delete, OBJ and JSON round-trips, undo / redo, malformed JSON and
out-of-range indices rejected, bad OBJ rejected, raster viewport determinism and
colour, BVH == brute force, PNG signature, ray-pick hit and miss.

## Design notes

- **Meshes are polygon meshes, not triangle soups** — editing extrude / bevel /
  chamfer works on n-gon faces, and the renderers fan-triangulate on the fly.
- **Undo is snapshot based**: scenes are small fixed-size value types with
  owned mesh arrays, so a snapshot is a deep clone plus a ring of 48 entries;
  this makes every command undoable with no per-operation inverse code.
- **The viewport draws near objects first** so the z-buffer rejects hidden
  floor/wall fragments before shading them, and specular terms are only
  evaluated when the half-vector is within 0.55 of the normal.
- **Ray tracing uses a median-split BVH** built from centroid bounds with an
  in-place partition; leaf size 4, depth capped at 24. The brute-force path is
  kept behind `--no-bvh` and is checked to be pixel-identical in the tests.
- **Determinism** — both renderers are pure functions of the scene; the tests
  compare PNG bytes across runs and compare the BVH and brute-force outputs.

## License

MIT (same as the repository).
