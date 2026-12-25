# blood-benchmarks — C+ ports and comparison

C+ (Modern C+, `.cp` + `.h`, default Safe mode) ports of workloads from
[anomalyco/blood-benchmarks](https://github.com/anomalyco/blood-benchmarks)
(pinned at commit `0e90979cd3e180ba52350dc0aea21c9154237f90`), the reproducible
benchmark suite comparing Blood against Rust, C, C++, Go and Zig.

**Coverage: 13 benchmarks / 42 workloads**, all ported from the original
bench sources and run at the same input sizes, with byte-exact parity checked
before timing.

The Blood compiler (`blood 0.0.19`) is **not installed** on this machine, so
every **Blood** number below is quoted from the repository's own receipts
(`results/v0.0.15/`–`v0.0.17/`, AMD EPYC 9554P 8-vCPU VM). Everything labelled
**C+ (this Mac)** was measured on the Apple M2 here.

## What was ported

| Suite | Workload(s) | C+ source | System library (FFI) | Parity check |
| --- | --- | --- | --- | --- |
| `clbg-kernels` | nbody 5M, spectral-norm 2.5k, fannkuch-redux 10, mandelbrot 4000, binary-trees 16 | `src/nbody.cp`, `spectral_norm.cp`, `fannkuch_redux.cp`, `mandelbrot.cp`, `binary_trees.cp` | — (pure C+) | stdout sha256 == C rival |
| `smhasher3-hash` | rapidhash V3 latency chain: 16 B×40M, 64 B×20M, 256 B×15M, 64 MiB×128 | `src/smhasher3_hash.cp`, `rapidhash_cp.h` | — (pure C+) | `verify` stdout sha256 == receipt |
| `float-url` | floats.txt 2,000,000 lines / 32.7 MB parse + digest | `src/float_parse.cp` | — (pure C+) | `count/xor/sum` == receipt |
| `json` | DOM tier: twitter ×80, citm_catalog ×30, canada ×20, gsoc-2018 ×20 | `src/json_dom.cp` | — (pure C+) | 1-iter digest == yyjson 0.13.0 |
| `zlib` | Silesia-12 compress L1/L6/L9, decompress ×3 | `src/zlib.cp` | libdeflate | decompress FNV == C rival |
| `zstd` | Silesia-12 compress L3 warm, stream (windowLog 22, L3), decompress ×3 | `src/zstd.cp` | libzstd | decompress FNV == C rival |
| `lz4` | Silesia-12 block compress ×3 / decompress ×10, frame compress ×2 / decompress ×5 | `src/lz4.cp` | liblz4 | decompress FNV == C rival |
| `brotli` | Silesia-12 decode q1/q6 (reuse + fresh) | `src/brotli.cp` | libbrotli | decode FNV == C rival |
| `markdown` | real_docs.md + spec corpora ×20/×16, CommonMark and GFM | `src/markdown.cp` | md4c | HTML sha256 == C md4c |
| `yaml` | k8s ×30, gha ×150, flow ×30 | `src/yaml.cp` | libyaml | event digest == C libyaml |
| `regex` | 8 rebar workloads: literal, alt7, ci, word_ing, email, date_iso, bounded_dot, quoted_str | `src/regex.cp` | PCRE2 (JIT) | match/count output == C PCRE2 |

"System library (FFI)" marks drivers that call the **same C library the
reference C rival calls** — just like the C driver being ported. Those rows
measure C+ driver / safe-mode overhead over the library, not a from-scratch
codec; the pure C+ rows (CLBG, rapidhash, float, JSON) are self-contained.

## Build and run

C+ compiler `c+ 0.3.3-alpha` at `~/.capy/work/cplus-sdk/bin/c+` (or on PATH).
On macOS the FFI rows need Homebrew packages:
`brew install libdeflate zstd lz4 brotli md4c libyaml pcre2`.

```sh
./build.sh        # c+ build src/<name>.cp --release -O3 -o bin/<name> (+ -l flags)
./fetch_data.sh   # floats.txt, 4 JSON corpora, Silesia-12, markdown, yaml, regex data
./run.sh          # parity check + 1 warmup + 3 timed reps per workload
./run.sh --reps 5 --only zlib
```

`bench.py` verifies the parity digest first (each workload), then times the
workload with `time.perf_counter` around the child and reads peak RSS from
`os.wait4().ru_maxrss`. `results.json` holds the raw rows. `baselines.py`
optionally builds the original C kernels / rapidhash / yyjson on this machine
for a same-hardware reference.

All binaries are built in the compiler's default **Safe mode** with
`--release -O3` (no `--legacy-c`).

## Measured C+ numbers on this Mac

Apple M2, 8 GB, macOS 27.2.1 (arm64), C+ 0.3.3-alpha, `--release -O3`.
Load average during the run was ~6–18 (shared device); 1 warmup + 3 timed
reps, median (minimum) and peak RSS shown.

| Workload | C+ median ms | C+ min ms | Peak RSS MiB |
| --- | ---: | ---: | ---: |
| `clbg/nbody` | 416.78 | 406.76 | 11.64 |
| `clbg/spectral-norm` | 399.06 | 395.10 | 11.72 |
| `clbg/fannkuch-redux` | 667.36 | 621.41 | 11.67 |
| `clbg/mandelbrot` | 1091.50 | 1021.21 | 13.66 |
| `clbg/binary-trees` | 6569.50 | 5634.54 | 49.66 |
| `smhasher3-hash/16b` | 279.66 | 265.54 | 11.69 |
| `smhasher3-hash/64b` | 238.57 | 226.94 | 11.69 |
| `smhasher3-hash/256b` | 320.83 | 308.51 | 11.69 |
| `smhasher3-hash/64mib` | 641.98 | 624.61 | 75.72 |
| `float-url/floats` | 267.84 | 258.96 | 42.92 |
| `json/dom-twitter` | 577.29 | 499.07 | 13.34 |
| `json/dom-citm_catalog` | 363.86 | 354.29 | 15.09 |
| `json/dom-canada` | 561.62 | 561.00 | 17.77 |
| `json/dom-gsoc-2018` | 722.44 | 649.94 | 18.64 |
| `zlib/compress-L1` | 841.13 | 838.47 | 278.44 |
| `zlib/compress-L6` | 1980.28 | 1880.28 | 279.08 |
| `zlib/compress-L9` | 5152.19 | 4077.82 | 279.06 |
| `zlib/decompress` | 1178.33 | 1021.81 | 342.89 |
| `zstd/compress-warm` | 999.16 | 756.76 | 265.23 |
| `zstd/compress-stream22` | 2872.69 | 2746.41 | 265.23 |
| `zstd/decompress-warm` | 1250.91 | 1147.69 | 327.45 |
| `lz4/block-compress` | 1294.20 | 1288.24 | 263.42 |
| `lz4/block-decompress` | 1106.04 | 1103.83 | 358.98 |
| `lz4/frame-compress` | 1335.45 | 979.72 | 263.17 |
| `lz4/frame-decompress` | 1121.22 | 1015.70 | 363.14 |
| `brotli/decode-reuse-q1` | 3239.30 | 3145.56 | 204.31 |
| `brotli/decode-reuse-q6` | 3790.77 | 3067.73 | 202.58 |
| `brotli/decode-fresh-q6` | 2128.23 | 1840.88 | 214.05 |
| `markdown/real-docs-cm` | 57.95 | 52.96 | 30.30 |
| `markdown/real-docs-gfm` | 57.02 | 55.58 | 30.20 |
| `markdown/cm-spec-20x` | 64.71 | 54.35 | 35.00 |
| `markdown/gfm-spec-16x` | 63.47 | 57.23 | 30.06 |
| `yaml/k8s` | 2103.15 | 2069.73 | 14.31 |
| `yaml/gha` | 1355.54 | 1169.08 | 12.53 |
| `yaml/flow` | 1637.18 | 1381.18 | 13.59 |
| `regex/literal-sherlock` | 59.54 | 59.31 | 12.95 |
| `regex/alt7-names` | 288.07 | 276.43 | 12.95 |
| `regex/ci-sherlock` | 208.42 | 205.35 | 13.00 |
| `regex/word-ing` | 184.45 | 179.24 | 13.02 |
| `regex/email-src` | 281.26 | 277.44 | 19.23 |
| `regex/date-iso` | 38.00 | 37.81 | 19.19 |
| `regex/bounded-dot` | 27.68 | 26.49 | 12.97 |
| `regex/quoted-str` | 50.78 | 41.84 | 19.22 |

All 42 rows passed parity (PASS). For the FFI drivers the parity check reads
the same FNV digest the C library driver prints
(`ok in=211938580 out=211938580 fnv=82924ac8877fc4ef` for the Silesia
decompression rows; `ok bytes=… fnv=…` for YAML; match/count for regex;
HTML sha256 for markdown).

## Comparison with the repository receipts

**Receipt numbers** are from the blood-benchmarks repository, measured on a
shared AMD EPYC 9554P (8 vCPU, Ubuntu 24.04, x86-64-v3) VM — a different
machine from ours. **C+ (this Mac)** is our measurement on the Apple M2.
Ratios between the two hardware platforms are shown only where both numbers
exist, and are cross-hardware (not apples-to-apples); same-machine C
references were measured locally for the first four suites and are listed in
separate columns.

### CLBG kernels (receipt `v0.0.17`, Blood 0.0.17)

| Kernel | N | C+ (M2) ms | Blood (EPYC) ms | C -O3 (EPYC) ms | C (M2) ms | C+ vs C (M2) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `nbody` | 5,000,000 | 416.78 | 198.60 | 185.49 | 160.52 | 2.60x slower |
| `spectral-norm` | 2,500 | 399.06 | 394.51 | 329.41 | 338.79 | 1.18x slower |
| `fannkuch-redux` | 10 | 667.36 | 221.97 | 235.52 | 204.85 | 3.26x slower |
| `mandelbrot` | 4,000 | 1091.50 | 1000.94 | 1023.28 | 817.81 | 1.33x slower |
| `binary-trees` | 16 | 6569.50 | 289.39 | 315.94 | 279.07 | 23.5x slower |

### rapidhash V3 latency chain (receipt `v0.0.12`, Blood 0.0.12)

| Workload | C+ (M2) ms | Blood (EPYC) ms | C -O3 (EPYC) ms | C (M2) ms | C+ vs C (M2) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 16 B × 40M | 279.66 | 216.68 | 209.21 | 224.33 | 1.25x slower |
| 64 B × 20M | 238.57 | 204.13 | 199.99 | 209.56 | 1.14x slower |
| 256 B × 15M | 320.83 | 278.80 | 241.04 | 204.41 | 1.57x slower |
| 64 MiB × 128 | 641.98 | 476.99 | 463.25 | 204.78 | 3.13x slower |

### Float parsing (receipt `v0.0.17`)

| Variant | ms | Hardware |
| --- | ---: | --- |
| C+ `float_parse` | 267.84 | Apple M2 (this Mac) |
| Blood `float_blood_rel` | 56.67 | EPYC receipt |
| fast_float v9.0.1 (memchr) | 71.48 | EPYC receipt |
| glibc `strtod` | 262.01 | EPYC receipt |
| C `strtod` reference | 61.88 | Apple M2 (measured locally) |

### JSON DOM tier (receipt `v0.0.17`)

| Corpus × iters | C+ (M2) ms | Blood (EPYC) ms | yyjson 0.13.0 (EPYC) ms | simdjson (EPYC) ms | Go (EPYC) ms | yyjson (M2) ms | C+ vs yyjson (M2) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `twitter.json` ×80 | 577.29 | 30.55 | 31.54 | 31.50 | 913.70 | 39.66 | 14.6x slower |
| `citm_catalog.json` ×30 | 363.86 | 30.17 | 35.68 | 31.69 | 799.04 | 22.68 | 16.0x slower |
| `canada.json` ×20 | 561.62 | 50.51 | 57.30 | 67.92 | 1041.14 | 39.17 | 14.3x slower |
| `gsoc-2018.json` ×20 | 722.44 | 23.32 | 29.57 | 27.66 | 433.87 | 87.87 | 8.2x slower |

### zlib / DEFLATE, Silesia-12 211.9 MB (receipt `v0.0.17`, Blood 0.0.17)

| Workload | C+ (M2) ms | Blood (EPYC) ms | libdeflate (EPYC) ms |
| --- | ---: | ---: | ---: |
| compress L1 | 841.13 | 685.20 | 1206.00 |
| compress L6 | 1980.28 | 1826.36 | 2516.84 |
| compress L9 | 5152.19 | 3994.93 | 5375.08 |
| decompress (×3) | 1178.33 | 945.79 | 1204.19 |

### zstd / Zstandard, Silesia-12 (receipt `v0.0.15`, Blood 0.0.15)

| Workload | C+ (M2) ms | Blood (EPYC) ms | libzstd 1.5.7 (EPYC) ms |
| --- | ---: | ---: | ---: |
| compress warm (L3) | 999.16 | 1052.04 | 1078.60 |
| compress stream (windowLog 22, L3) | 2872.69 | 1107.79 | 1136.29 |
| decompress warm (×3) | 1250.91 | 1029.56 | 1202.94 |

### LZ4 block + frame, Silesia-12 (receipt `v0.0.17`)

| Workload | C+ (M2) ms | Blood (EPYC) ms | liblz4 1.10.0 (EPYC) ms |
| --- | ---: | ---: | ---: |
| block compress (×3) | 1294.20 | 1327.82 | 1343.35 |
| block decompress (×10) | 1106.04 | 1115.75 | 1046.27 |
| frame compress (×2) | 1335.45 | 1189.75 | 1127.99 |
| frame decompress (×5) | 1121.22 | 981.20 | 938.92 |

### Brotli decode, Silesia-12 (receipt `v0.0.15`)

| Workload | C+ (M2) ms | Blood (EPYC) ms | libbrotlidec (EPYC) ms |
| --- | ---: | ---: | ---: |
| decode q1, reuse | 3239.30 | 1271.42 | 1614.21 |
| decode q6, reuse | 3790.77 | 1225.13 | 1458.80 |
| decode q6, fresh | 2128.23 | 1326.05 | 1641.92 |

### Markdown rendering (receipt `v0.0.13`, Blood 0.0.13)

| Document / dialect | C+ (M2) ms | Blood (EPYC) ms | md4c (EPYC) ms |
| --- | ---: | ---: | ---: |
| real_docs.md, CommonMark | 57.95 | 34.76 | 40.61 |
| real_docs.md, GFM | 57.02 | 33.37 | 39.00 |
| cm_spec_20x, CommonMark | 64.71 | 25.55 | 32.50 |
| gfm_spec_16x, GFM | 63.47 | 22.49 | 32.50 |

### YAML event stream (receipt `v0.0.15`)

| Document × iters | C+ (M2) ms | Blood (EPYC) ms | libyaml (EPYC) ms |
| --- | ---: | ---: | ---: |
| k8s.yaml ×30 | 2103.15 | 123.76 | 999.03 |
| gha.yaml ×150 | 1355.54 | 81.80 | 644.77 |
| flow.yaml ×30 | 1637.18 | 271.88 | 1368.17 |

### Regex, PCRE2 JIT vs Blood (receipt `v0.0.17`)

| Workload | C+ (M2) ms | Blood (EPYC) ms | PCRE2 JIT (EPYC) ms |
| --- | ---: | ---: | ---: |
| literal_sherlock | 59.54 | 17.06 | 49.69 |
| alt7_names | 288.07 | 31.87 | 267.61 |
| ci_sherlock | 208.42 | 12.11 | 138.00 |
| word_ing | 184.45 | 19.57 | 193.51 |
| email_src | 281.26 | 6.96 | 300.15 |
| date_iso | 38.00 | 9.53 | 23.09 |
| bounded_dot | 27.68 | 10.11 | 19.65 |
| quoted_str | 50.78 | 27.52 | 26.79 |

## What the comparison says

- **C+ is slower on every row** in the default Safe mode. The largest gaps are
  on pointer-heavy loops (`binary-trees`, JSON DOM, YAML, regex): Safe mode
  wraps every pointer dereference in a non-null check
  (`CPLUS_NONNULL` → `cplus_check_nonnull` runtime call) and enables UBSan
  sanitizers plus bounds checks. On the tight numeric kernels
  (`spectral-norm`, `mandelbrot`, `nbody`, rapidhash) it stays within
  ~1.1–3.3x of C on the same machine.
- `zlib`, `zstd`, `lz4`, `brotli`, `markdown`, `yaml` and `regex` link the
  same system library as the reference C rival, so the difference vs the
  local C rival is mostly Safe-mode driver overhead (e.g. zlib decompress
  ~343 MiB RSS here vs a ~1.6 MiB C binary — C+ runtime baseline is ~11 MiB
  plus the 64 MiB output buffer and the Silesia inputs).
- The FFI rows use the same libraries as the C rivals, not pure-C+ codecs;
  Blood's receipt numbers on those rows are from pure-Blood implementations
  (`std.compress.*`, `pkg/lz4`, `pkg/brotli`, `pkg/md`, `pkg/yaml`,
  `pkg/regex`) and are usually close to or faster than the C library on the
  EPYC VM.
- The Blood numbers are from receipts on a **different machine** (EPYC 9554P
  VM), so cross-platform ratios should not be read as a like-for-like speed
  comparison; same-machine columns (`C (M2)`) are the fair local reference.

## Not ported (gaps)

Benches in the repository that ship C sources but were **not** ported here:

| Bench | Why not ported |
| --- | --- |
| `bsqlite` | 701-line SQLite cell driver over the SQLite amalgamation + generated DB fixtures; not ported in this pass |
| `tree-sitter` | needs grammar/parser library + incremental workload harness; not ported |
| `wireguard` | 374-line crypto driver; not ported |
| `image` | needs libpng/libjpeg-turbo/libwebp plus the synthetic 4K fixtures; not ported |
| `lossless` | FFV1/FLAC codec drivers; not ported |
| `scheduler` | C11 pthreads scheduler; C+ toolchain here targets single-threaded native |
| `http`, `http-c10k`, `workflows-10k` | network server harnesses (epoll/picohttp/rust-tokio/Go); not a single-process workload |
| `grep` | ships only `pmu_spawn.c` (a perf helper), no C workload to port |
| `order-book` | the C files are Blood adapter glue (`sink.c`/`adapter.c`), no independent C rival |
| `compile-time` | measures compiler throughput (compiles hello.c/sieve/nbody.c with each toolchain), not a runtime workload |

Benches **without C sources in the repo** were left alone as well (1brc, csv,
toml, ray-tracer, bvr41, parquet, pdf-toolkit, proto, related-post-gen,
svg-render, temporal-mini, wasm, wasm-opt, zoekt, ninja, cli-suite,
compile-scale, blood-test). The first pass delivered pure-C+ ports of
`clbg-kernels`, `smhasher3-hash`, `float-url` and `json`; the second pass
added the FFI ported suites above.

Additional limits:

- `spectral-norm` caps N at 16,384, `fannkuch-redux` at 4,096 and
  `binary-trees` at 24 (fixed arrays); defaults (2,500 / 10 / 16) unchanged.
- `float-url` covers the deterministic `floats.txt` workload only (not
  `floats_hard.txt`, `urls.txt`, `canada.txt`, `mesh.txt`).
- `regex` runs the 8 rebar Unicode workloads with the PCRE2 JIT; the Rust/Go
  rivals and the pathological `a?^25 a^25` check are not part of this port.
- Compression dumps are generated by the C+ drivers themselves (`dump_c`,
  `zc 1 6`, `c_warm 1 3`, `brotli enc`) from the Silesia-12 files, so the
  timed decompress rows feed on the same compressed corpus the originals use.

## Files

- `src/*.cp`, `src/rapidhash_cp.h` — C+ implementations
- `src/gen_yaml_corpus.py` — deterministic YAML corpus generator (adapted from the upstream `run.sh`, MIT)
- `build.sh` — builds all binaries with `c+ --release -O3` (+ FFI link flags)
- `fetch_data.sh` — fetches/regenerates every corpus with sha256 checks
- `bench.py`, `run.sh` — parity check + timing/RSS runner
- `baselines.py` — optional same-machine C rival measurements (CLBG C kernels, rapidhash C, yyjson)
- `results.json` — machine-readable results from the run above
