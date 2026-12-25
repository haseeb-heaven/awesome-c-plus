# marrow-diorama benchmark results

Measured on this Apple Silicon MacBook Pro (macOS 26/27, arm64) with the release
binary (`c+ build --release`), headless mode `--bench N`: full voxel DDA
raytrace at 480x300 (upscaled 2x to 960x600), no window, plus 50 full world
mesh rebuilds to time the chunk mesher. Reproduce with
`python3 benchmarks/marrow-diorama/bench.py`.

| Frames | ms / frame | Frames per second | Chunk mesh (8 chunks, 8928 faces) |
| ---: | ---: | ---: | ---: |
| 120 | 32.8 | 30.5 | 1.33 ms / world |
| 300 | 30.4 | 32.9 | 1.35 ms / world |
| 600 | 31.1 | 32.1 | 1.40 ms / world |

Notes:
- 144,000 primary rays per frame, each traced with an Amanatides-Woo DDA
  through the 64x32x24 voxel grid, early-terminated at the world bounding box.
- The mesher emits only exposed faces (16-byte vertices, 4 per face) into a
  512 KiB bump arena per chunk; a full 8-chunk world rebuild is ~1.35 ms
  (6.6M faces/s).
- The release build keeps C+ runtime safety checks on (`--release`).
