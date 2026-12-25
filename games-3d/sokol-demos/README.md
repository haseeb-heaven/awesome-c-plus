# sokol demos in Modern C+

Demos built on the [sokol](https://github.com/floooh/sokol) header libraries
(zlib, Andre Weissflog), vendored in `sokol/` and converted from the
[sokol-samples](https://github.com/floooh/sokol-samples) (MIT) sources.

| Demo | Sample | Screenshot |
| --- | --- | --- |
| `triangle.cp` | `glfw/triangle-glfw.c` | `../../docs/screenshots/sokol-demos/sokol_triangle.png` |
| `cube.cp` | `glfw/cube-glfw.c` | `../../docs/screenshots/sokol-demos/sokol_cube.png` |

The GLFW window/context glue of the samples is replaced by `sokol_app.h`
(the normal way sokol applications get a window), and the handful of
`vecmath.h` helpers used by the cube sample are reimplemented in the demo
with the same row-major formulas.

## Run

```sh
./build.sh && SOKOL_PROOF=1 ./bin/triangle && SOKOL_PROOF=1 ./bin/cube
SOKOL_PROOF=1 ./bin/triangle
./build.sh
```

Proof mode renders a few frames, reads the framebuffer back with
`glReadPixels`, saves it as a PNG (through stb_image_write) under
`screenshots/`, and exits.  The runner builds the sokol implementation
object (`sokol/sokol.c`, compiled as Objective-C on macOS), the
argument-safe Objective-C class-message stubs the link needs
(`gen_objc_stubs.py`), and the stb implementation object.
