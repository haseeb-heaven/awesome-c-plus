# blood-benchmarks — C+ ports and comparison

C+ (Modern C+, `.cp` + `.h`, default Safe mode) ports of workloads from
[anomalyco/blood-benchmarks](https://github.com/anomalyco/blood-benchmarks)
(pinned at commit `0e90979cd3e180ba52350dc0aea21c9154237f90`), the reproducible
benchmark suite that compares Blood against Rust, C, C++, Go and Zig.

The originals were cloned, read (`README.md`, `METHODOLOGY.md`, each
`bench.toml`) and the C+ implementations reproduce the *same workload* at the
*same input sizes*:
same kernels and N values, the same 2,000,000-line float corpus, the same
four simdjson corpora with the same iteration counts, and the same rapidhash V3
latency-chain loop. Output parity is checked byte-for-byte before timing.

The Blood compiler (`blood 0.0.19`) is **not installed** on this machine, so
the Blood numbers below come from the repository's own receipts
(`results/v0.0.17/` and `results/v0.0.12/`), measured on a different host.
Everything labelled "C+ (this Mac)" was measured here.

## Benchmarks covered (8 workloads across 4 suites)

| Suite | Workload | Input | C+ source |
| --- | --- | --- | --- |
| `clbg-kernels` | `nbody` | N = 5,000,000 | [src/nbody.cp](src/nbody.cp) |
| `clbg-kernels` | `spectral-norm` | N = 2,500 | [src/spectral_norm.cp](src/spectral_norm.cp) |
| `clbg-kernels` | `fannkuch-redux` | N = 10 | [src/fannkuch_redux.cp](src/fannkuch_redux.cp) |
| `clbg-kernels` | `mandelbrot` | N = 4,000 | [src/mandelbrot.cp](src/mandelbrot.cp) |
| `clbg-kernels` | `binary-trees` | N = 16 | [src/binary_trees.cp](src/binary_trees.cp) |
| `smhasher3-hash` | rapidhash V3 latency chain | 16 B × 40M, 64 B × 20M, 256 B × 15M, 64 MiB × 128 | [src/smhasher3_hash.cp](src/smhasher3_hash.cp), [src/rapidhash_cp.h](src/rapidhash_cp.h) |
| `float-url` | f64 parse + digest | `floats.txt`, 2,000,000 lines / 32,707,230 B | [src/float_parse.cp](src/float_parse.cp) |
| `json` | DOM parse + checksum walk | `twitter.json` ×80, `citm_catalog.json` ×30, `canada.json` ×20, `gsoc-2018.json` ×20 | [src/json_dom.cp](src/json_dom.cp) |

## Build and run

```sh
# 1. C+ compiler (v0.3.3-alpha) on PATH, or at ~/.capy/work/cplus-sdk/bin/c+
./build.sh          # c+ build src/<name>.cp --release -O3 -o bin/<name>
./fetch_data.sh     # regenerates floats.txt + downloads the 4 JSON corpora (sha256 checked)
./run.sh            # parity check + 1 warmup + 3 timed reps per workload
./run.sh --reps 5   # what the numbers below were measured with
./run.sh --only json
```

`bench.py` is the runner: it first verifies the parity digest, then times each
workload `--reps` times (wall clock with `perf_counter` around the child,
peak RSS from `os.wait4().ru_maxrss`) and writes `results.json`.
The C+ binaries are built in the compiler's default **Safe mode** with
`--release -O3` (no `--legacy-c`).

## Measured C+ numbers on this Mac

Host: **Apple M2**, 8 GB, macOS 27.2.1 (arm64), C+ 0.3.3-alpha,
`--release -O3`, default Safe mode. The device is shared (load average ~20
during the run), so wall times fluctuate; 1 warmup + 5 timed reps,
median shown with the minimum in parentheses.

| Workload | C+ median ms | C+ min ms | Peak RSS MiB | Parity |
| --- | ---: | ---: | ---: | :---: |
| `clbg/nbody` | 430.31 | 383.84 | 11.64 | PASS |
| `clbg/spectral-norm` | 368.62 | 365.85 | 11.72 | PASS |
| `clbg/fannkuch-redux` | 706.61 | 666.42 | 11.67 | PASS |
| `clbg/mandelbrot` | 1018.86 | 1005.63 | 13.66 | PASS |
| `clbg/binary-trees` | 9007.90 | 6585.49 | 49.89 | PASS |
| `smhasher3-hash/16b` | 293.76 | 280.78 | 11.69 | PASS |
| `smhasher3-hash/64b` | 367.81 | 254.76 | 11.69 | PASS |
| `smhasher3-hash/256b` | 432.11 | 371.37 | 11.69 | PASS |
| `smhasher3-hash/64mib` | 850.39 | 737.78 | 75.72 | PASS |
| `float-url/floats` | 475.60 | 457.49 | 42.91 | PASS |
| `json/dom-twitter` (80 iters) | 662.89 | 589.85 | 13.34 | PASS |
| `json/dom-citm_catalog` (30 iters) | 521.69 | 413.98 | 15.09 | PASS |
| `json/dom-canada` (20 iters) | 688.85 | 664.17 | 17.77 | PASS |
| `json/dom-gsoc-2018` (20 iters) | 1044.53 | 968.19 | 18.64 | PASS |

Parity checks (all byte-exact):

- CLBG kernels: stdout sha256 equals the C rival's stdout sha256 and the
  receipt's `stdout_sha256` (nbody `a2097856…`, spectral-norm `f9d5b5e3…`,
  fannkuch `26f4debe…`, mandelbrot `b99a2fbe…`, binary-trees `3b9e63e2…`).
- `smhasher3_hash verify`: stdout sha256
  `0b82b5d1f444e61d785b8b5fb1da795d61a799265a49ac5f1d85c798c11ff1bb`, the
  receipt's `expected_stdout_sha256`.
- `float_parse`: `count=2000000 xor=5c110f6cea553dbc sum=a3edabd2dfc01758`,
  the receipt's `floats.txt expected_stdout`.
- `json_dom`: all four 1-iteration digest lines match `yyjson 0.13.0`'s
  `dom` output exactly (same fields, hashes and number-bit sum).

## Comparison with the repository receipts

**Receipt numbers** come from the blood-benchmarks repository
(`results/v0.0.17/` for CLBG, float, JSON; `results/v0.0.12/` for rapidhash)
and were measured on a **shared AMD EPYC 9554P (8 vCPU, Ubuntu 24.04,
x86-64-v3) VM** with Blood 0.0.17 / 0.0.12 and `clang-23 -O3`. They are
`exploratory` tier, not bare-metal. **C+ (this Mac)** and **C (this Mac)** were
measured on the **Apple M2** here in the same session; the C references are the
original bench C sources (or yyjson 0.13.0 / strtod for the parsing rows)
built locally with `clang -O3`.

### CLBG kernels (strict 1:1)

| Kernel | N | C+ (this Mac) ms | Blood receipt ms | C -O3 receipt ms | C (this Mac) ms | C+ / C on this Mac |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `nbody` | 5,000,000 | 430.31 | 198.60 | 185.49 | 160.52 | 2.68x slower |
| `spectral-norm` | 2,500 | 368.62 | 394.51 | 329.41 | 338.79 | 1.09x slower |
| `fannkuch-redux` | 10 | 706.61 | 221.97 | 235.52 | 204.85 | 3.45x slower |
| `mandelbrot` | 4,000 | 1018.86 | 1000.94 | 1023.28 | 817.81 | 1.25x slower |
| `binary-trees` | 16 | 9007.90 | 289.39 | 315.94 | 279.07 | 32.3x slower |

### rapidhash V3 latency chain (smhasher3-hash)

| Workload | C+ (this Mac) ms | Blood receipt ms | C -O3 receipt ms | C (this Mac) ms | C+ / C on this Mac |
| --- | ---: | ---: | ---: | ---: | ---: |
| 16 B × 40M | 293.76 | 216.68 | 209.21 | 224.33 | 1.31x slower |
| 64 B × 20M | 367.81 | 204.13 | 199.99 | 209.56 | 1.75x slower |
| 256 B × 15M | 432.11 | 278.80 | 241.04 | 204.41 | 2.11x slower |
| 64 MiB × 128 | 850.39 | 476.99 | 463.25 | 204.78 | 4.15x slower |

### Float parsing (float-url, 2M lines / 32.7 MB)

| Variant | ms | Where measured |
| --- | ---: | --- |
| C+ `float_parse` (this Mac) | 475.60 | Apple M2, safe mode |
| Blood `float_blood_rel` | 56.67 | EPYC receipt v0.0.17 |
| fast_float v9.0.1 (memchr) | 71.48 | EPYC receipt v0.0.17 |
| glibc `strtod` | 262.01 | EPYC receipt v0.0.17 |
| C `strtod` reference (this Mac) | 61.88 | Apple M2, libc strtod |

### JSON DOM tier (yyjson / Blood / simdjson / Go)

| Corpus × iters | C+ (this Mac) ms | Blood receipt ms | yyjson 0.13.0 receipt ms | simdjson receipt ms | Go receipt ms | yyjson (this Mac) ms | C+ / yyjson on this Mac |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `twitter.json` ×80 | 662.89 | 30.55 | 31.54 | 31.50 | 913.70 | 39.66 | 16.7x slower |
| `citm_catalog.json` ×30 | 521.69 | 30.17 | 35.68 | 31.69 | 799.04 | 22.68 | 23.0x slower |
| `canada.json` ×20 | 688.85 | 50.51 | 57.30 | 67.92 | 1041.14 | 39.17 | 17.6x slower |
| `gsoc-2018.json` ×20 | 1044.53 | 23.32 | 29.57 | 27.66 | 433.87 | 87.87 | 11.9x slower |

### Peak RSS

| Workload | C+ (this Mac) MiB | Blood receipt MiB | C (this Mac) MiB |
| --- | ---: | ---: | ---: |
| `clbg/nbody` | 11.64 | 1.57 | 1.61 |
| `clbg/spectral-norm` | 11.72 | 1.54 | 1.72 |
| `clbg/fannkuch-redux` | 11.67 | 1.56 | 1.59 |
| `clbg/mandelbrot` | 13.66 | 3.49 | 3.56 |
| `clbg/binary-trees` | 49.89 | 9.38 | 5.66 |
| `smhasher3-hash/64mib` | 75.72 | — | 65.62 |
| `float-url/floats` | 42.91 | — | 32.81 |
| `json/dom-gsoc-2018` | 18.64 | — | 11.36 |

The C+ binaries carry roughly 11 MiB of fixed runtime footprint in Safe mode
(small C programs on this machine measure ~1.6 MiB). The arena DOM for JSON is
also larger than yyjson's: `json_dom` sizes its value tape at `len/8` values
(24 B each).

## What the comparison says

- **C+ is slower on every row here, by 1.1x to 32x versus C on the same
  machine.** The gap is the C+ **Safe mode runtime instrumentation**, not the
  algorithm:
  - every pointer dereference is wrapped in a non-null check
    (`CPLUS_NONNULL` → `cplus_check_nonnull` runtime call),
  - pointer/array subscripts get bounds checks, and
  - `--release -O3` keeps the UBSan sanitizer set enabled
    (`-fsanitize=alignment,array-bounds,...,signed-integer-overflow`).
  For `nbody`, passing the SoA `System` by value and avoiding local array
  copies removes most bounds checks and gets within ~2.7x of C; rebuilding
  with `--sanitize=none` drops it to ~0.16 s (about C speed), but that flag is
  not the default Safe mode, so the reported number stays at the default.
- The pointer-heavy rows pay the most: `binary-trees` (a non-null check per
  node pointer in recursive `item_check`), the JSON DOM walk (per-value non-null
  checks on the parser state and stats pointer), and the float parser
  (a check per input byte in the digit loop).
- On the two Linux-EPYC receipt columns, Blood's 0.0.17 thin-LTO builds are
  close to `clang-23 -O3` C (within ~±10%) on CLBG and rapidhash; the C+ ports
  do not reach that yet in default Safe mode.
- `mandelbrot` and `spectral-norm` are the closest: the arithmetic is
  floating-point with few pointer dereferences, so C+ stays within 1.1–1.25x
  of the local C reference.

## Not ported (gaps)

The remaining blood-benchmarks suites were not ported in this pass:

- **Not self-contained / needs private `anomalyco/blood` sources or external
  toolchains**: `1brc`, `bsqlite`, `bvr41`, `cli-suite`, `compile-time`,
  `compile-scale`, `csv`, `http`, `http-c10k`, `markdown` (pkg/md),
  `regex` (pkg/regex), `lz4`, `zlib`, `zstd`, `scheduler`, `workflows-10k`.
- **Large or multi-file ports left for a follow-up**: `ray-tracer`
  (830–1,980-line Blood scenes), `order-book`, `tree-sitter`, `svg-render`,
  `toml`, `yaml`, `wasm`, `wasm-opt`, `zoekt`, `parquet`, `pdf-toolkit`,
  `proto`, `temporal-mini`, `related-post-gen`, `image`.
- Some generated corpora (`floats_hard.txt`, `canada.txt`/`mesh.txt` for
  float-url, `urls.txt` URL-parse workload) are not part of the C+ port; only
  the deterministic `floats.txt` workload was implemented.
- `spectral-norm` caps N at 16,384, `fannkuch-redux` at 4,096 and
  `binary-trees` at 24 (fixed-size arrays / shift guard); the benchmark
  defaults (2,500 / 10 / 16) are unchanged.

## Files

- `src/*.cp`, `src/rapidhash_cp.h` — C+ implementations
- `build.sh` — builds all binaries with `c+ --release -O3`
- `fetch_data.sh` — regenerates/downloads the corpora (sha256-checked)
- `bench.py`, `run.sh` — parity check + timing/RSS runner
- `baselines.py` — optional same-machine C rival measurements (CLBG C kernels, rapidhash C, yyjson)
- `results.json` — machine-readable results from the run above
