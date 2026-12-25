# C+ Language Demos

The 16 language demos from the C+ source repository
([haseeb-heaven/c-plus](https://github.com/haseeb-heaven/c-plus), `demos/`),
collected here as a buildable, tested and benchmarked showcase project.  Each
demo isolates one C+ language feature — from plain C interop to RAII
resources, borrows, classes, default arguments, range-for and the `.hp`
standard-library wrappers.

The sources keep their upstream names (`A_hello.c` … `P_std_library.cp`,
`O_extensions.hp`, `J_modern_io.stdin`) and were adjusted only where the
current v0.3.3-alpha compiler requires it (see
[Toolchain adjustments](#toolchain-adjustments)).

## Demo index

| Letter | Demo | Language feature | Source | Run |
| --- | --- | --- | --- | --- |
| A | `A_hello` | Ordinary C interoperability | [A_hello.c](A_hello.c) | `bin/A_hello` |
| B | `B_bounds` | Bounds check aborts an out-of-bounds read (safe failure) | [B_bounds.c](B_bounds.c) | `bin/B_bounds` (expected abort) |
| C | `C_resource` | Deterministic resource cleanup on normal and early return | [C_resource.c](C_resource.c) | `bin/C_resource` |
| D | `D_class` | Struct-based classes and methods, value and pointer dispatch | [D_class.c](D_class.c) | `bin/D_class` |
| E | `E_networking` | POSIX sockets with RAII listener/connection cleanup | [E_networking.c](E_networking.c) | `bin/E_networking` |
| F | `F_concurrency` | RAII lock guard over native threads | [F_concurrency.c](F_concurrency.c) | `bin/F_concurrency` |
| G | `G_borrow` | Valid borrow of a scoped resource | [G_borrow.c](G_borrow.c) | `bin/G_borrow` |
| H | `H_allocation_borrow` | Managed allocation, tracked length, borrowed view | [H_allocation_borrow.c](H_allocation_borrow.c) | `bin/H_allocation_borrow` |
| I | `I_raii_safe` | Cleanup across loop `continue` and early returns | [I_raii_safe.c](I_raii_safe.c) | `bin/I_raii_safe` |
| J | `J_modern_io` | Type-generic `print`/`scan` without format specifiers | [J_modern_io.c](J_modern_io.c) | `bin/J_modern_io < J_modern_io.stdin` |
| K | `K_state_class` | Stateful class with `auto` inference | [K_state_class.c](K_state_class.c) | `bin/K_state_class` |
| L | `L_class_lifecycle` | Class constructor and destructor integrated with RAII | [L_class_lifecycle.c](L_class_lifecycle.c) | `bin/L_class_lifecycle` |
| M | `M_default_args` | Default arguments filled at each call site | [M_default_args.c](M_default_args.c) | `bin/M_default_args` |
| N | `N_range_for` | Range-based `for` over fixed and managed ranges | [N_range_for.c](N_range_for.c) | `bin/N_range_for` |
| O | `O_extensions` | Recommended `.cp`/`.hp` extensions with automatic header lowering | [O_extensions.cp](O_extensions.cp), [O_extensions.hp](O_extensions.hp) | `bin/O_extensions` |
| P | `P_std_library` | Standard library as RAII `.hp` wrappers over libc/POSIX | [P_std_library.cp](P_std_library.cp) | `bin/P_std_library` |

## Build

The demos need C+ v0.3.3-alpha.  Put `c+` on `PATH` or set `CPLUS`.

```bash
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./apps/demos/build.sh            # --release (default); writes apps/demos/bin/<name>
./apps/demos/build.sh --debug    # -O0 build
./apps/demos/build.sh A_hello    # build selected demos by name
```

`build.sh` honors `$CPLUS`, builds each demo with `c+ build <src> --release
-o bin/<name>`, and on macOS arm64 also copies the release binaries to
`apps/demos/dist/<name>-macos-arm64`.  (Linux builds work the same way; Windows is
not supported because the C+ 0.3.3-alpha SDK ships no Windows compiler — see
`build.ps1`.)

## Run all

```bash
./apps/demos/run_all.sh                 # build (release) + run + PASS/FAIL summary
./apps/demos/run_all.sh --no-build      # reuse apps/demos/bin/
./apps/demos/run_all.sh --debug         # debug build and run
./apps/demos/run_all.sh B_bounds        # only the named demo(s)
./apps/demos/run_demos.sh               # upstream-compatible alias for run_all.sh
```

`run_all.sh` runs every demo, compares its output with the expected text, and
prints `N passed, M failed`.  Demo `B_bounds` is expected to abort; the
harness treats its non-zero exit and bounds diagnostic as a PASS.

![run_all output](../../docs/screenshots/demos/run-all.png)

## Demo B: intentional safety failure

`B_bounds` reads `samples[9]` from a four-element array through a `volatile`
index so the error happens at run time.  C+ aborts instead of corrupting
memory:

```text
$ apps/demos/bin/B_bounds
valid: 30
C+ error: index 9 is outside the bounds of 'samples' (length 4)
$ echo $?
134
```

The bad access never reaches the `this line must not be reached` print.  A
*constant* bad index (`samples[9]`) is rejected even earlier, at compile time:

```text
error: [CPLUS-BOUNDS] constant array index 9 is outside the bounds of 'samples'
help: array contains 4 elements; valid indices are 0..3
```

## Toolchain adjustments

The upstream demos were written for an earlier compiler snapshot.  With C+
v0.3.3-alpha (warnings are treated as errors by default) five files needed a
small adjustment to compile; every other source is byte-for-byte upstream:

- **E_networking.c** — removed the manual `Connection_drop(&conn)` after the
  connection was already marked destroyed; the RAII destructor closes it at
  scope exit, as the original comment intended.
- **F_concurrency.c** — the mutex is now a file-scope resource shared by the
  three workers instead of a stack borrow passed to `pthread_create` (the
  v0.3.3 borrow checker rejects stack borrows escaping to threads).
- **H_allocation_borrow.c** — the helper receives the managed array (so its
  extent is provable) and the tracked length is cast to `size_t` for `%zu`.
- **K_state_class.c** — the average uses an explicit zero-count guard and
  floating-point division, because the integer division-by-zero check cannot
  prove the count non-zero inside a method.
- **P_std_library.cp** — ported to the v0.3.3 stdlib names and API:
  `string`/`vector`/`mutex`/`guard` with `push_back`, `size()` and `at()`.

A release build prints a benign `warning: C+ runtime source not found; runtime
library will not be instrumented by the selected sanitizers` from the SDK;
the build harness logs it to `bin/<name>.build.log`.

## Tests

```bash
python3 -m pytest tests/demos -q
# or
python3 -m unittest discover -s tests/demos -t tests/demos -p 'test_*.py' -v
```

See [tests/demos/README.md](../../tests/demos/README.md).  The suite builds every
demo with `build.sh`, runs every binary, asserts exact output (tokens for the
socket demo, expected abort for `B_bounds`), checks the 16
`apps/demos/dist/*-macos-arm64` binaries, verifies the `run_all.sh`/`run_demos.sh`
summaries, and checks the compile-time rejection of a constant bad index.

## Benchmarks

Measured on this Mac (Apple Silicon MacBook Pro, arm64, macOS) with
`python3 benchmarks/demos/bench.py`; full numbers and methodology are in
[benchmarks/demos/results.md](../../benchmarks/demos/results.md).

| Benchmark | C+ (ms) | Plain C (ms) | C+ / C |
| --- | ---: | ---: | ---: |
| `bounds_sum` — dynamic index over managed array (bounds checks) | 47.45 | 24.79 | 1.91x |
| `alloc_churn` — 500k managed alloc/release cycles | 124.71 | 3.81 | 32.75x |
| `guard_mutex` — RAII lock guard, 3 threads x 50k increments | 12.05 | 4.77 | 2.52x |
| `class` — 10M class-method calls | 65.63 | 3.28 | 20.02x |

Demo startup times are ~5.3–8.1 ms per binary (`F_concurrency` 12.0 ms with
thread creation); the full per-demo table is in `results.md`.

![benchmark output](../../docs/screenshots/demos/benchmark.png)

## Release binaries

Release builds are copied to `apps/demos/dist/`:

```text
apps/demos/dist/A_hello-macos-arm64
apps/demos/dist/B_bounds-macos-arm64
...
apps/demos/dist/P_std_library-macos-arm64
```

## Layout

```text
apps/demos/
  A_hello.c … P_std_library.cp   demo sources (upstream names)
  O_extensions.hp                modern header included by O_extensions.cp
  J_modern_io.stdin              input for the print/scan demo
  build.sh, build.ps1            build scripts
  run_all.sh                     build + run + PASS/FAIL harness
  run_demos.sh                   upstream-compatible alias for run_all.sh
  bin/                           built binaries (git-ignored)
  dist/                          release binaries (committed on macOS arm64)
  out/                           captured outputs and diffs (git-ignored)
```
