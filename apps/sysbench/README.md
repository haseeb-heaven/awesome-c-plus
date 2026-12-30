# sysbench — Native CPU & Memory Micro-Benchmark Suite in Modern C+ (port of Goose sysbench)

sysbench is a Modern C+ port of [awesome-goose sysbench](https://github.com/haseeb-heaven/awesome-goose/blob/main/src/cli/sysbench/sysbench.goose) (Goose, MIT): a self-verifying suite of four micro-benchmarks that prints a colorized ANSI report with proportional Unicode bars or structured JSON.

![sysbench quick run](../../docs/screenshots/sysbench/quick.png)

## Why C+

The workload definitions are ported 1:1 so results are directly comparable with the Goose original: the same prime sieve, the same Mandelbrot iteration order, a quicksort over splitmix64-seeded `i64` keys, and a 4096-byte-chunk memory hash using the Goose stdlib string hash. The report format (spacing, Unicode block bars, truecolor SGR codes, JSON layout) matches the original, and both binaries assert the same invariants (sieve counts 17,984/148,933, deterministic sort and memory-hash checksums).

## Workloads

| Benchmark | Full suite | Quick suite (`--quick`) | Verified |
| --- | --- | --- | --- |
| Prime Sieve | 2,000,000 limit | 200,000 limit | prime count (148,933 / 17,984) |
| Mandelbrot | 512×512, 80 iterations | 256×256, 80 iterations | iteration count |
| Quicksort | 250,000 `i64` keys | 50,000 `i64` keys | non-decreasing order + deterministic checksum |
| Mem Hash | 8 MB | 2 MB | deterministic checksum |

## Build and run

```sh
bash apps/sysbench/build.sh          # macOS / Linux -> bin/sysbench, dist/sysbench-macos-arm64
apps/sysbench/bin/sysbench --quick
apps/sysbench/bin/sysbench --json
apps/sysbench/bin/sysbench --test
```

Options: `--quick`/`-q`, `--json`, `--no-color`, `--test`, `--help`/`-h`.

Windows: `build.ps1` builds `bin/sysbench.exe` with the C+ Windows SDK (not run on Windows here).

### Output

Text report (`--no-color` shown without ANSI):

```text
=== Goose Native SysBench (Quick Suite) ===

Workload                  Time (ms)   Throughput          Profile

----------------------------------------------------------------------

Prime Sieve (200K)             0.4     560.2 M nums/s  █░░░░░░░░░░░░░░░░░
...
Total elapsed: 9.1 ms   All mathematical invariants verified.
```

JSON (`--json`):

```json
{"mode":"quick","results":[
{"name":"Prime Sieve (200K)","elapsed_ms":0.4,"rate":547.9,"unit":"M nums/s"}
,
{"name":"Mandelbrot (256x256)","elapsed_ms":6.0,"rate":267.9,"unit":"M iter/s"}
,
{"name":"Quicksort (50K i64)","elapsed_ms":2.7,"rate":18.7,"unit":"M keys/s"}
,
{"name":"Mem Hash (2 MB)","elapsed_ms":0.2,"rate":10000.0,"unit":"MB/s"}
]}
```

## Run in the browser (WebAssembly)

Built to `web/wasm/sysbench.wasm` by `web/build-wasm.sh` from this same source
(`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`). The
benchmark loops run untouched in wasm; `--quick` uses the 200K / 256×256 / 50K /
2 MB sizes and `--json` prints the structured report. The virtual terminal
renders the ANSI report as coloured rows. Try it in `web/index.html`
(`?app=sysbench`).

## Tests

```sh
python3 -m pytest tests/sysbench -q
```

`tests/sysbench/test_sysbench.py` builds the binary if needed and checks the exact help text, the
`--test` self tests, JSON schema and workload names for quick/full modes, text report layout
(header, rows, Unicode bars, total line), ANSI color sequences, flag combinations, and an optional
differential shape comparison with the Goose original.

## Benchmark

Baseline: Goose `sysbench` v2.2.1 macOS arm64 release binary. Run
`python3 benchmarks/sysbench/bench.py`; median of 7 `--quick --json` runs:

| Workload | Goose (ms) | C+ (ms) | C+ / Goose |
| --- | ---: | ---: | ---: |
| Prime Sieve (200K) | 0.20 | 0.50 | 2.50x slower |
| Mandelbrot (256x256) | 4.50 | 5.60 | 1.24x slower |
| Quicksort (50K i64) | 2.90 | 2.90 | 1.00x |
| Mem Hash (2 MB) | 0.20 | 0.30 | 1.50x slower |
| End-to-end process | 13.62 | 18.19 | 1.34x slower |

| Metric | Goose | C+ | C+ / Goose |
| --- | ---: | ---: | ---: |
| Binary size | 111,352 bytes | 99,816 bytes | 0.90x |

The C+ release build keeps runtime safety checks enabled, which is the main cost on the tight
sieve/hash loops. Full numbers: [benchmarks/sysbench/results.md](../../benchmarks/sysbench/results.md).
