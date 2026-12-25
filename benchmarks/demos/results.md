# C+ demos benchmark results

Measured on this machine with `python3 benchmarks/demos/bench.py`.

- Machine: Haseebs-MacBook-Pro.local (Apple Silicon MacBook Pro, arm64, macOS)
- Compiler: C+ 0.3.3-alpha (`--release`, runtime safety checks stay on)
- Baseline: the same workload written in plain C, compiled with `cc -O2`
- Iterations: median of 5 runs per benchmark, median of 15 process runs per demo
- Outputs: every C+ benchmark prints the same value as its plain-C baseline

## Language-feature benchmarks

| Benchmark | C+ (ms) | Plain C (ms) | C+ / C | What it measures |
| --- | ---: | ---: | ---: | --- |
| `bounds_sum` | 47.45 | 24.79 | 1.91x | Sum of 4 x 4M elements through a dynamic index into a managed array (runtime bounds check on every access) vs a `malloc`'d C array |
| `alloc_churn` | 124.71 | 3.81 | 32.75x | 500k allocate/write/release cycles of a 16-int block (managed allocation + automatic free) vs `malloc`/`free` |
| `guard_mutex` | 12.05 | 4.77 | 2.52x | 3 threads x 50,000 increments under the C+ RAII lock guard vs manual `pthread_mutex_lock/unlock` |
| `class` | 65.63 | 3.28 | 20.02x | 10M `Accumulator.add` class-method calls vs plain C struct + free functions |

The bounds and allocation rows show the cost of the guarantees: every index is
checked and every managed allocation carries hardened metadata.  The mutex row
is dominated by thread creation and includes the `--release` safety runtime.
The class row also includes the per-operation checked arithmetic that stays on
in `--release` (a classic `int` overflow would otherwise wrap silently).

## Demo startup time

Median wall time of each demo binary (process spawn + run, 15 runs).

| Demo | Median (ms) |
| --- | ---: |
| `A_hello` | 5.26 |
| `C_resource` | 6.47 |
| `D_class` | 5.94 |
| `E_networking` | 6.81 |
| `F_concurrency` | 11.98 |
| `G_borrow` | 6.03 |
| `H_allocation_borrow` | 6.13 |
| `I_raii_safe` | 5.46 |
| `J_modern_io` | 8.07 |
| `K_state_class` | 5.87 |
| `L_class_lifecycle` | 6.00 |
| `M_default_args` | 5.68 |
| `N_range_for` | 5.70 |
| `O_extensions` | 5.94 |
| `P_std_library` | 5.58 |

`B_bounds` is omitted because it intentionally aborts.  The ~6 ms floor is
the process launch + C+ safety runtime initialization on this machine.

## Reproduce

```bash
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
python3 benchmarks/demos/bench.py
```
