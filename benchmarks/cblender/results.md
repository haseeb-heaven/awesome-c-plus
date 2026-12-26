# cblender — benchmark results
Measured on this machine (Apple Silicon MacBook Pro, macOS arm64) with the release binary `apps/cblender/dist/cblender-macos-arm64` built by `build.sh` (C+ 0.3.3-alpha, `--release --sanitize=none`). Reproduce with `python3 benchmarks/cblender/bench.py --write`.
## Scene
Built-in studio scene: 4 objects, 591 polygon faces, 1070 triangles after triangulation, 3 lights, 5 materials.
## Mesh and file operations
| Operation | Time |
| --- | --- |
| Primitive generation (cube 2 + sphere 48x24 + torus 48x24) | 0.0182 ms |
| Extrude one cube face | 0.0004 ms |
| Bevel one cube face | 0.0002 ms |
| Chamfer one cube corner | 0.0003 ms |
| Undo snapshot (deep clone of the studio scene) | 0.0048 ms |
| OBJ export, studio scene (591 faces) | 0.826 ms |
| OBJ import, studio scene | 0.308 ms |

## Software rasterizer viewport (Phong shading per pixel, z-buffer, 3 lights)
| Resolution | ms / frame | fps |
| --- | --- | --- |
| 960x640 | 35.336 ms | 28.3 |
| 1280x800 | 81.385 ms | 12.3 |
| CLI `viewport 960x720` end-to-end (process start + render + PNG) | 71.2 ms | — |

## Ray tracer (primary + shadow rays, stratified AA)
| Configuration | Time | Notes |
| --- | --- | --- |
| BVH, 480x320, 1 sample | 71.7 ms | 2,142,259 primary rays/s |
| Brute force, 480x320, 1 sample | 1783.6 ms | 63.87x slower than the BVH build |
| BVH, 960x640, 2x2 samples | 1365.8 ms | 1,799,399 primary rays/s |
| CLI `render 800x600 --samples 2` end-to-end (process start + render + PNG) | 3842.3 ms | `raytrace+bvh samples=2` |

## Baseline comparison: pure-Python ray-triangle reference
A direct Python port of the same primary-ray loop (Möller–Trumbore against the same triangulated studio scene, same camera, no BVH, no shading, no shadows) on this machine:
| Implementation | Resolution | Time | Primary rays/s |
| --- | --- | --- | --- |
| C+ ray tracer, BVH + shadows + shading, 1 sample | 96x72 | 7.4 ms | 934,054 |
| C+ ray tracer, brute force, 1 sample | 96x72 | 71.5 ms | 96,671 |
| Python reference, first hit only | 96x72 | 17095.3 ms | 404 |

The C+ BVH tracer is **2,310x faster** than the Python reference at the same resolution while also doing shadow rays and full Phong shading. Note that process start-up (~20 ms) dominates the CLI timings of the very small renders.
## Notes
- The timing rows report the best (minimum) observation over repeated runs, since this shared bench machine sees load spikes from other build jobs; the mesh and OBJ numbers are small enough to be dominated by cache effects.
- The rasterizer shades every visible pixel per frame in software; a GPU-backed viewport (SDL3 GPU API) would be faster for very large scenes, and is out of scope for this software-renderer build.
- No Blender installation is present on the benchmarking machine, so the baseline here is the Python reference above and the brute-force vs BVH comparison inside cblender itself.
