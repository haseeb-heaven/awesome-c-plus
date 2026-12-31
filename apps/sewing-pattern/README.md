# sewing-pattern — cloth constraint solver & pattern layout

A cloth simulator and pattern layout tool written in C+: a **Cloth class** whose **Structure-of-Arrays (SoA)** particle and constraint state lives in **C+ std::vector containers**, stepped at a **fixed 1/60 s timestep** with an accumulator, with a native mesh preview where you drag the gold control points. Patterns export to **SVG** and **JSON**.

| Settled cloth | After a gust (G) |
| --- | --- |
| ![sewing-pattern mesh preview](../../docs/screenshots/sewing-pattern/sewing-pattern.png) | ![sewing-pattern after gust](../../docs/screenshots/sewing-pattern/sewing-pattern-gust.png) |

## Why C+?

The `Cloth` and `SewPattern` classes, exporter, CLI and SDL3 mesh preview live in `src/cloth_core.cp` with shared constants in `src/cloth_core.h`, compiled by the C+ driver in default checked mode (`c+ build --release`) on the C+ stdlib SDL3 facade (`stdlib/gfx_sdl3.hp`, `stdlib/input.hp`).

## How it works

* **Stdlib containers** — `Cloth` holds its particle and constraint state in C+ `std::vector` containers sized once in `Cloth::init`; the stepper never allocates. The selftest asserts the storage sizes are unchanged after hundreds of steps (`384` particle slots, `1418` constraint slots for the default mesh).
* **SoA layout** — `px, py, ox, oy, pinx, piny, pinned` vectors for particles; `ca, cb, crest, cstiff` vectors for constraints. Cache-friendly sweeps over each array; nothing is interleaved.
* **Pattern mesh** — `cols × rows` grid (default 24×16 = 384 particles) with horizontal + vertical structural constraints (stiffness 0.92) and diagonal shear constraints (stiffness 0.35). Default mesh: 1,418 constraints.
* **Fixed timestep** — `Cloth::advance(frame_dt)` accumulates real time and steps `Cloth::step(1/60)` up to 6 times per frame; a 1/30 s frame performs exactly 2 steps.
* **Solver** — Verlet integration with damping and gravity (900 px/s²), sinusoidal wind + gust decays, 8 Gauss-Seidel constraint iterations per step (pinned handles have zero inverse mass), floor collision with friction.
* **Control points** — the three top-row handles are pinned particles with targets; dragging calls `Cloth::move_handle`. The solver responds and settles.
* **Export** — SVG draws layer polylines + vertical ribs + control handles; JSON stores meta stats, handles, all particles `[x, y, pinned]`, and all constraints `[a, b, rest, stiffness]`.

## Pattern pieces (jhsu/Clothing3D parity)

The original **clothes3d** (jhsu) is a pattern editor: it reads and writes
`pattern.json` files made of pieces, each a list of points with a `kind`
(`Turn` or `Curve`), and computes each piece's perimeter, area and bounds.
Our app reads that same JSON layout:

```sh
sewing-pattern --pattern apps/sewing-pattern/samples/bodice.json
# pieces=2
# piece Front bodice closed=1 points=8 perimeter=1234.4 area=94525.0 bounds=0.0,0.0,250.0,430.0
# piece Sleeve closed=0 points=4 perimeter=560.3 area=0.0 bounds=350.0,0.0,600.0,380.0
sewing-pattern --pattern-svg <pattern.json> out.svg     # render the pieces as SVG
sewing-pattern --pattern-gui <pattern.json>             # open the pattern view; Tab toggles cloth/pattern
```

In the pattern view, `Turn` points are dark and `Curve` points blue; the
cloth simulater stays available with `Tab`.

## Usage

```sh
sewing-pattern                             # open the interactive simulator
sewing-pattern --steps 240                 # headless: simulate N steps and print stats
sewing-pattern --steps 120 --export-svg mesh.svg --export-json mesh.json
sewing-pattern --bench 20000               # time N steps
sewing-pattern --cols 10 --rows 8 --iterations 12 --steps 60
sewing-pattern --selftest                  # 10 headless physics/export checks
sewing-pattern --version
```

Headless `--steps` output (stable format, parsed by the tests):

```text
steps=240 max_stretch=1.1207 avg_stretch=0.0062 energy=0.0000 checksum=14708592974226399271 particles=384 constraints=1418
```

In the window: drag a gold control point, `Space` pause/resume, `G` gust, `R` reset, `S` export `sewing-pattern.svg` + `sewing-pattern.json` to `~/sewing-pattern-out/`.

## Build

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh          # -> bin/sewing-pattern and dist/sewing-pattern-macos-arm64
```

Linux: `./build.sh` builds the headless solver/CLI (`--steps`, `--bench`, `--export-*`, `--selftest`).
Windows: see `build.ps1` (requires SDL3 development files).

## Tests

```sh
python3 -m pytest tests/sewing-pattern/test_sewing_pattern.py -q    # 9 tests
```

Tests check selftest, `--steps` stats, determinism (identical checksum across runs), SVG/JSON export contents, custom mesh sizes, benchmark throughput, and a GUI end-to-end run that presses `G` then `S` and asserts the exported files appear.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27, arm64) with `benchmarks/sewing-pattern/bench.py` (24×16 mesh, 384 particles, 1,418 constraints, 8 iterations):

| Metric | Value |
| --- | --- |
| Release binary size | 96,896 bytes |
| Solver throughput (`--bench 20000`) | 220.35 µs/step → 4,538 steps/s (86× realtime at 60 Hz) |
| 20,000 steps wall time | 4,406.96 ms |
| Settled max stretch / avg stretch | 1.1201 / 0.0062 |
| `--selftest` (10 checks incl. ~2,000 sim steps + exports) | 450 ms |
| SVG export (120 steps) | 12,340 bytes |
| JSON export (120 steps) | 53,881 bytes |
| GUI cold start to window | 371 ms |
| Idle RSS | 121.4 MB (60 fps redraw loop ≈ 22 % of one core) |

See [benchmarks/sewing-pattern/results.md](../../benchmarks/sewing-pattern/results.md).
