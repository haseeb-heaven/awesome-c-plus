# cblender — benchmark results
Measured on this machine (Apple Silicon MacBook Pro, macOS arm64) with the release binary `apps/cblender/dist/cblender-macos-arm64` built by `build.sh` (C+ 0.3.3-alpha, `--release --sanitize=none`). Reproduce with `python3 benchmarks/cblender/bench.py --write`.
## Scene
Built-in studio scene: 4 objects, 591 polygon faces, 1070 triangles after triangulation, 3 lights, 5 materials.
## Mesh and file operations
| Operation | Time |
| --- | --- |
| Primitive generation (cube 2 + sphere 48x24 + torus 48x24) | 0.0188 ms |
| Extrude one cube face | 0.0003 ms |
| Bevel one cube face | 0.0003 ms |
| Chamfer one cube corner | 0.0003 ms |
| Undo snapshot (deep clone of the studio scene) | 0.0047 ms |
| OBJ export, studio scene (591 faces) | 0.865 ms |
| OBJ import, studio scene | 0.302 ms |

## Software rasterizer viewport (Phong shading per pixel, z-buffer, 3 lights)
| Resolution | ms / frame | fps |
| --- | --- | --- |
| 960x640 | 25.471 ms | 39.3 |
| 1280x800 | 41.108 ms | 24.3 |
| CLI `viewport 960x720` end-to-end (process start + render + PNG) | 52.0 ms | — |

## Ray tracer (primary + shadow rays, stratified AA)
| Configuration | Time | Notes |
| --- | --- | --- |
| BVH, 480x320, 1 sample | 56.9 ms | 2,699,473 primary rays/s |
| Brute force, 480x320, 1 sample | 1257.4 ms | 24.52x slower than the BVH build |
| BVH, 960x640, 2x2 samples | 917.0 ms | 2,680,029 primary rays/s |
| CLI `render 800x600 --samples 2` end-to-end (process start + render + PNG) | 700.7 ms | `raytrace+bvh samples=2` |

## Baseline comparison: pure-Python ray-triangle reference
A direct Python port of the same primary-ray loop (Möller–Trumbore against the same triangulated studio scene, same camera, no BVH, no shading, no shadows) on this machine:
| Implementation | Resolution | Time | Primary rays/s |
| --- | --- | --- | --- |
| C+ ray tracer, BVH + shadows + shading, 1 sample | 96x72 | 3.7 ms | 1,868,108 |
| C+ ray tracer, brute force, 1 sample | 96x72 | 58.9 ms | 117,351 |
| Python reference, first hit only | 96x72 | 3565.4 ms | 1,939 |

The C+ BVH tracer is **964x faster** than the Python reference on the same 96x72 image. This is a **combined language + algorithm (BVH) + shading-features comparison**, not a like-for-like language speedup: the Python reference is brute force with no shading or shadows, while the C+ number uses the BVH and Phong shading. Against the like-for-like no-BVH C+ brute-force renderer (58.9 ms, still with Phong shading and shadows) the ratio is 61x. The headline ratios use the median of 5 runs after one warm-up. Note that process start-up (~20 ms) dominates the CLI timings of the very small renders.
## Notes
- The ray-trace baseline rows are medians of 5 runs after one warm-up; the in-process mesh/raster rows are the best (minimum) of 3 runs, since this shared bench machine sees load spikes from other build jobs. The mesh and OBJ numbers are small enough to be dominated by cache effects.
- The rasterizer shades every visible pixel per frame in software; a GPU-backed viewport (SDL3 GPU API) would be faster for very large scenes, and is out of scope for this software-renderer build.
- No Blender installation is present on the benchmarking machine, so the baseline here is the Python reference above and the brute-force vs BVH comparison inside cblender itself.
