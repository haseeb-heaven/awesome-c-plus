# cblender tests

End-to-end tests for `apps/cblender`. They drive the built binary only (no
network, no third-party Python packages) and cover the CLI, the `.cbs` script
runner, geometry editing, OBJ/JSON round-trips, the software rasterizer, the
BVH ray tracer, the golden render and a real SDL3 GUI session on macOS.

```sh
# from the repository root
python3 -m pytest -q tests/cblender            # or: scripts/test-all.sh cblender
# without pytest
python3 -m unittest discover -s tests/cblender -t tests/cblender -p 'test_*.py'
```

`setUpModule` builds `apps/cblender/bin/cblender` by running `build.sh`
(requires the C+ compiler, SDL3 and zlib). Set `CBLENDER_SKIP_BUILD=1` to reuse
an existing binary.

## What runs

| Class | Coverage |
| --- | --- |
| `CliTest` | release binary + `dist/` present, `--help`, `--version`, `--selftest` (18 checks), unknown command / bad option, `studio` + `info`, missing/invalid scene files |
| `ScriptTest` | six primitives with exact counts, manifold closedness, extrude / bevel / chamfer volumes, object transforms, object colour/material, selection move/scale/rotate, face delete, undo/redo stack, 14 negative script inputs (bad shape, out-of-range face, missing selection, bad bevel thickness, zero chamfer, missing number, unknown object, empty undo/redo, unknown command, zero scale, unknown material, missing load file, material limit) |
| `ObjTest` | OBJ export (world space, per-vertex normals) → import round-trip, CLI `import-obj` / `export-obj`, `--object` filter, negative OBJ inputs (out-of-range index, no faces, missing file, unknown object) |
| `RenderTest` | 200×150 ray-traced PNG (determinism, red cube pixels, teal sphere pixels, sky/floor gradients), BVH vs brute force byte-identical output, shaded/wire/both viewport modes, golden image comparison (`golden/ray_160x120.png`, mean abs diff < 1), render negative inputs |
| `EndToEndTest` | a full modelling session in one `.cbs` script (primitives, colour, bevel, extrude, lights, camera, save, undo/redo, OBJ export, ray render, raster viewports), CLI re-render of the saved scene matches the in-script render byte for byte, reload + edit + save, bench smoke |
| `GuiTest` (macOS) | `--frames 3` smoke run; a live SDL3 window driven with System Events: `O` exports `cblender-export.obj`, `A` adds a Cube, `Cmd+S` saves `cblender-scene.json`, `P` ray-traces `cblender-render.png` (960×720), `Esc` quits |

The golden reference is `golden/golden.cbs` (a plane, a bevelled cube and a
sphere lit by a directional + a point light). Regenerate it only if the renderer
changes intentionally:

```sh
sed "s/{OUT}/\/tmp\/cbt/g" tests/cblender/golden/golden.cbs > /tmp/golden.cbs
apps/cblender/bin/cblender script /tmp/golden.cbs
cp /tmp/cbt/golden.png tests/cblender/golden/ray_160x120.png
cp /tmp/cbt/golden.json tests/cblender/golden/scene.json
```

The GUI test needs Accessibility permission for `osascript` / System Events and
the `~/.capy/work/tools/winid` helper (used to find the window); it is skipped
on non-macOS hosts.
