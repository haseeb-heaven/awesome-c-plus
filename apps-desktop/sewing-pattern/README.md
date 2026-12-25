# sewing-pattern — cloth constraint solver & pattern layout

A cloth simulator and pattern layout tool written in C+: a **Structure-of-Arrays (SoA)** particle/constraint solver that lives entirely in a **fixed 2 MiB arena**, stepped at a **fixed 1/60 s timestep** with an accumulator, with a native mesh preview where you drag the gold control points. Patterns export to **SVG** and **JSON**.

| Settled cloth | After a gust (G) |
| --- | --- |
| ![sewing-pattern mesh preview](../../docs/screenshots/sewing-pattern/sewing-pattern.png) | ![sewing-pattern after gust](../../docs/screenshots/sewing-pattern/sewing-pattern-gust.png) |

## Why C+?

The solver, exporter and CLI live in `src/cloth_core.cp` (plain C in a `.cp` source compiled with the C+ driver, `--release`). The interactive preview is an AppKit view (`src/pattern_view.m`) that draws directly from the solver's SoA arrays and runs a 60 Hz timer. The alpha 0.3.3 ownership analyzer cannot model the fixed-arena reuse and racy timer state, so the driver runs with `--legacy-c`.

## How it works

* **Fixed arena** — one 2 MiB block is bump-allocated at init; there is no allocation inside the stepper. The selftest asserts the arena watermark is unchanged after hundreds of steps (`63,376 / 2,097,152` bytes used for the default mesh).
* **SoA layout** — `px[], py[], ox[], oy[], pinx[], piny[], pinned[]` for particles; `ca[], cb[], crest[], cstiff[]` for constraints. Cache-friendly sweeps over each array; nothing is interleaved.
* **Pattern mesh** — `cols × rows` grid (default 24×16 = 384 particles) with horizontal + vertical structural constraints (stiffness 0.92) and diagonal shear constraints (stiffness 0.35). Default mesh: 1,418 constraints.
* **Fixed timestep** — `sew_advance(frame_dt)` accumulates real time and steps `sew_step(1/60)` up to 6 times per frame; a 1/30 s frame performs exactly 2 steps.
* **Solver** — Verlet integration with damping and gravity (900 px/s²), sinusoidal wind + gust decays, 8 Gauss-Seidel constraint iterations per step (pinned handles have zero inverse mass), floor collision with friction.
* **Control points** — the three top-row handles are pinned particles with targets; dragging calls `sew_move_handle`. The solver responds and settles.
* **Export** — SVG draws layer polylines + vertical ribs + control handles; JSON stores meta stats, handles, all particles `[x, y, pinned]`, and all constraints `[a, b, rest, stiffness]`.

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
./build.sh          # -> bin/sewing-pattern and dist/sewing-pattern/sewing-pattern-macos-arm64
```

Linux: `./build.sh` builds the headless solver/CLI (`--steps`, `--bench`, `--export-*`, `--selftest`).
Windows: see `build.ps1` (GUI unsupported: AppKit shim; headless command documented).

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
