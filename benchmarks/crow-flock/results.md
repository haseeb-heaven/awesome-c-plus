# crow-flock benchmark results

Measured on this Apple Silicon MacBook Pro (macOS 26/27, arm64). **2048 boids,
300 simulation steps (1/60 s) per implementation, same world (1280x800 torus),
same spatial hash grid (cell 32, 40x25), same boid rules.** Each number is the
wall time of actually running the implementation on this machine via
`python3 benchmarks/crow-flock/bench.py`.

| Implementation | Steps / second | ms per frame | Boid-steps / second | Relative to C+ grid |
| --- | ---: | ---: | ---: | ---: |
| **C+ native, spatial hash grid (release)** | 465.5 | 2.15 | 953k | 1.00x |
| C+ native, naive O(N^2) (`--naive`) | 112.3 | 8.91 | 230k | 0.24x |
| Node.js 26 (V8, `baseline.mjs`) | 553.2 | 1.81 | 1.13M | 1.19x |
| WebAssembly (`flock.wasm`) in Node 26 | 246.0 | 4.07 | 504k | 0.53x |
| Pure Python 3.15 (`baseline.py`) | 18.7 | 53.5 | 38k | 0.04x |

Speedups of the C+ grid build: **4.1x** over C+ naive, **24.9x** over Python,
0.84x of V8's JIT-compiled typed-array baseline (V8 wins this microbenchmark by
~19%) and 1.9x faster than the same C core compiled to WebAssembly and driven
from Node (module-call overhead per step is included in the WASM number).

Notes:
- `pair_checks_per_frame` at the 300-step mark is 66,652 for the grid vs
  4,192,256 for the naive path (63x fewer distance evaluations); the grid
  count grows over time as the flock clusters.
- The WebAssembly build (`games-3d/crow-flock/bin/flock.wasm`, 3.7 KB) compiles
  the same `flock_core.h` with `clang --target=wasm32 -nostdlib` and exports
  `flock_init/flock_step/flock_hash`. Its state hash after 120 steps of 1000
  boids equals the native binary's hash (`d68f9d2e`), asserted by
  `tests/crow-flock/test_crow.py`.
- Python's number is 60 steps (not 300) because it is ~25x slower per step;
  the per-step rate is what is compared.
