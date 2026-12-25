# cplus-anything benchmark results

Binary: `dist/cplus-anything-macos-arm64`; example port `apps/cplus-anything/bin/slugify-port`.

| Operation | cplus-anything (C+ release) | Baseline |
| --- | ---: | ---: |
| Binary size | 299,376 B (292.4 KiB) | — |
| Cold start `version` (median of 30) | 2.78 ms | — |
| Scan one 8-line Python file (incl. process start, median of 10) | 3.6 ms | — |
| Scan 120 files / 2,520 lines (median of 5) | 31 ms · 82,187 lines/s · 3914 files/s | Python regex baseline: 9 ms · 269,880 lines/s |
| JSON report size for the corpus | 558,282 B | — |
| difftest 16 cases (prebuilt port, median of 10) | 78 ms | — |
| difftest 16 cases (c+ build + run, median of 3) | 931 ms | — |

Measured with `python3 benchmarks/cplus-anything/bench.py` on Darwin arm64 (27.2.0), Python 3.15.3.

Notes:

- The corpus is 120 generated files of Python, JS, Go and Rust source, 2,520 lines total.
- The Python baseline runs 14 compiled regexes per line and stops at the first hit — the same short-circuit shape as the C+ checker.
- `difftest` (build + run) includes one `c+ build --release` of the slugify port; the prebuilt row is harness overhead only.
