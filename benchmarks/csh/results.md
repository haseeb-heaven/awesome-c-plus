# csh benchmark results

Measured on this machine: arm64 (Apple Silicon MacBook Pro), macOS 27.2.1,
C+ 0.3.3-alpha release build (`apps/csh/build.sh --release`).

Baselines: `/bin/sh` (bash 3.2 in POSIX mode, the system shell) and
`/bin/bash` (Homebrew bash). Each row is the median wall-clock time of 3 runs
of a script executed by the shell, measured with `bench.py` (see the method
below). One benchmark session, all numbers in milliseconds.

| Workload | csh | /bin/sh | bash | csh vs /bin/sh |
| --- | ---: | ---: | ---: | --- |
| Startup (`-c true`), 30 runs | 2.88 | 5.01 | 2.36 | 1.74x faster |
| `while [ $i -lt 20000 ]` loop | 44.0 | 85.7 | 84.7 | 1.95x faster |
| `for` over 20,000 items (`$(seq 1 20000)`) | 30.9 | 30.5 | 28.7 | 1.01x slower |
| 5,000 shell function calls | 23.7 | 32.5 | 29.4 | 1.37x faster |
| Arithmetic loop × 20,000 (`x=$((i*2+1))`) | 49.7 | 125.0 | 105.4 | 2.51x faster |
| 200 command substitutions `$(echo hi)` | 129.0 | 140.4 | 139.6 | 1.09x faster |
| 200 pipelines `echo $i \| cat > /dev/null` | 524.0 | 557.3 | 633.1 | 1.06x faster |
| Parse-only 5,000-line script (`-n`) | 6.9 | 107.7 | 116.6 | 15.6x faster |

### Run-to-run range

The machine was shared while measuring, so fork-heavy and subprocess-heavy
rows move between sessions. Across three sessions:

| Workload | csh range | /bin/sh range |
| --- | ---: | ---: |
| Startup | 2.73 – 2.88 ms | 3.61 – 5.01 ms |
| `while` × 20,000 | 41.0 – 51.7 ms | 75.8 – 85.7 ms |
| `for` × 20,000 | 21.0 – 30.9 ms | 27.8 – 38.0 ms |
| 5,000 function calls | 17.1 – 23.7 ms | 32.3 – 36.9 ms |
| Arithmetic × 20,000 | 49.7 – 83.1 ms | 120.2 – 125.0 ms |
| 200 command substitutions | 129.0 – 179.6 ms | 140.4 – 251.2 ms |
| 200 pipelines | 524.0 – 1021.0 ms | 502.4 – 675.3 ms |
| Parse-only 5,000 lines | 6.9 – 11.0 ms | 107.7 – 139.2 ms |

In one of the three sessions the pipeline case measured csh at 1021 ms against
502 ms for `/bin/sh` (2.0x slower); in the other two sessions csh was slightly
faster. The parse-only, arithmetic and `while`-loop differences are consistent
across sessions. `for` loop throughput is at parity within noise.

## Method

`python3 benchmarks/csh/bench.py [--json out.json]`

- **startup** — median of 30 `shell -c true` process launches.
- **language workloads** — each script is executed 3 times; the reported value
  is the median wall-clock time of the 3 runs (the script itself is the same
  for every shell).
- **parse-only** — generated 5,000-line script run with `-n` (no execution) so
  only parsing and AST construction are timed.

No numbers here are estimated; they are printed by `bench.py` on this machine.
Reproduce with:

```sh
python3 benchmarks/csh/bench.py
```
