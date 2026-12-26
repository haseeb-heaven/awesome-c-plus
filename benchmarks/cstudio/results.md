# cstudio benchmark results

Machine: Apple Silicon MacBook Pro (Apple M-series, macOS arm64), C+ 0.3.3-alpha.
Command: `python3 benchmarks/cstudio/bench.py` (medians of 3–10 runs; the binary
was built with `./build.sh` in `--release` mode).

Stress file: `apps/uq/src/uq.cp` (264.0 kB, 7,005 lines) — the largest C+ source
in the repository.

| Benchmark | Median | Notes |
| --- | ---: | --- |
| Startup (`cstudio --version`) | 12.00 ms | 10 runs, median (includes SDL3 dynamic linking) |
| Outline: 226 symbols from `uq.cp` | 19.01 ms | full-file symbol scan |
| Highlight: 73,735 tokens from `uq.cp` | 36.09 ms | 7.32 MB/s, ~2.04M tokens/s (includes writing 73,735 lines) |
| Project search: 18 hits over 206 kB | 14.74 ms | 14.36 MB/s |
| LSP round-trip (`--lsp-probe`) | 880.63 ms | spawns server + `c+ check` (compiler dominates) |
| Built-in selftest (13 checks incl. pty) | 30.48 ms | `SELFTEST PASS 13/13` |

## Baseline comparison

| Workload | cstudio | Baseline | Result |
| --- | ---: | ---: | --- |
| Case-insensitive project search (`greeter`, 206 kB tree) | 14.74 ms | `rg -i -n greeter` 10.21 ms | cstudio is 1.44× slower |
| Diagnostics parsing | 7–11 ms parse overhead over plain `c+ check` | `c+ check` alone | the compiler dominates (`c+ check` took 190–260 ms across runs; total `cstudio --diagnostics` 201–495 ms) |

Run-to-run variance in the LSP and diagnostics rows comes from the external C+
compiler process (`c+ check`), not from cstudio's own code; the symbol scan,
lexer and search numbers are stable to within ~15%.

## Notes

* Symbol extractor and lexer are single-pass over the source and scale linearly
  (a 264 kB file is processed in under 20 ms / 36 ms respectively).
* Project search is a straightforward line scan with case folding; it is close
  to ripgrep on a small tree (1.44× slower) because ripgrep uses SIMD and
  parallel workers.
* The GUI's live LSP diagnostics re-run `c+ check` on a 900 ms debounce; the
  editor stays responsive because the check runs in the language-server
  subprocess, not on the UI thread.
