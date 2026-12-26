# cformat benchmark results

Measured on this machine: **Apple M2 MacBook Pro, macOS arm64, 8 GB RAM**,
C+ compiler v0.3.3-alpha, release build (`apps/cformat/bin/cformat`), against
**clang-format 17.0.4** (`/opt/homebrew/bin/clang-format`, `--style=LLVM`) as
the baseline formatter.

Repro: `python3 benchmarks/cformat/bench.py` (add `--json` for machine-readable
output, `--repeats N` to change the number of runs; default 11).

## Corpus

`bench.py` generates a deterministic C+ corpus: 240 copies of a struct plus a
function with a `for` loop, nested `if`/`else`, a `switch` with `case`/`default`,
a pointer check and a `printf`.

| Property | Value |
| --- | ---: |
| Lines | 4,083 |
| Bytes | 121,040 (0.115 MiB) |
| Formatted output SHA-256 | `e9a32577198d7164a63a283ce0c3dfb5d267df79f6ef98d5cf0683c3b5b4796c` |
| Idempotent (`--check` on the formatted output exits 0) | yes |

## Results (median of 15 end-to-end process runs)

Wall time is measured around the process; CPU is the child's user+system time
from `getrusage`; peak RSS is `maximum resident set size` from
`/usr/bin/time -l`.

| Metric | cformat (C+) | clang-format 17.0.4 | C+ / clang-format |
| --- | ---: | ---: | ---: |
| Median wall time | 38.11 ms | 856.09 ms | 0.04x (22.5x faster) |
| Median CPU time | 13.52 ms | 95.91 ms | 0.14x (7.1x faster) |
| Throughput (wall) | 3.03 MB/s | 0.13 MB/s | 22.5x |
| Throughput (lines/s) | 107,146 | — | — |
| Startup, 1-line file (median) | 18.87 ms (CPU 2.73 ms) | — | — |
| Peak RSS | 4.0 MiB (4,112,384 bytes) | 32.1 MiB (33,701,888 bytes) | 0.13x |
| Binary size | 150,328 bytes | 3,099,968 bytes | 0.05x |

Repeated runs on this shared machine move in absolute wall time (between
34.9 ms and 44.2 ms for cformat and 635–856 ms for clang-format) while the
ratio stays in the same band: CPU 0.13x–0.14x (7.1x–7.6x faster) and wall
0.04x–0.06x (17x–22x faster). The table above is one complete 15-repeat run;
the output digest is identical across runs.

clang-format is a general C/C++/ObjC formatter and is used here only as a
throughput baseline; the two tools deliberately produce different layouts
(clang-format reflows and breaks expressions, cformat preserves line structure
and wraps at a width), so the outputs are not digest-compared.

## Repository corpus

Formatting every C+ source file in the showcase (70 files: `apps/*/src/*.{cp,hp}`
and `games/*/src/*.{cp,hp}`) with one process per file took 1,275 ms wall — 55
files/s end to end including process startup — with 70/70 files formatted and
zero errors. Each output is byte-identical when formatted a second time.

## Reproduce

```sh
bash apps/cformat/build.sh --release
python3 benchmarks/cformat/bench.py --repeats 15
```
