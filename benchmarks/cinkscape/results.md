# cinkscape benchmarks

Measured on **Apple M2, macOS arm64** (Haseeb's MacBook Pro) with the release
build (`apps/cinkscape/build.sh`, `c+ build --release`).
Reproduce with:

```sh
python3 benchmarks/cinkscape/bench.py --iters 12
```

The benchmark script drives the shipped binary (`cinkscape bench` for parse /
rasterise / PNG encode, `cinkscape edit --op-file` for editing) and
`rsvg-convert` (librsvg — the reference SVG rasteriser installed on this
machine) on the same inputs at the same output size. Timings are the minimum
of 5 runs of 12 iterations each; the rasteriser runs at **2×2 supersampling**
(4 samples per pixel) for anti-aliasing.

## Rasterise + PNG encode

| Document | Output | Shapes | SVG parse | Rasterise (2×2 SS) | PNG encode | Total | Effective pixels/s | `rsvg-convert` (incl. its process start) | Comparison |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `logo.svg` | 480×320 | 10 | 0.007 ms | 18.59 ms | 5.34 ms | **23.93 ms** | 6.4 MP/s | 76.06 ms | cinkscape 3.2× faster |
| `shapes.svg` | 640×400 | 12 | 0.009 ms | 32.30 ms | 8.77 ms | **41.07 ms** | 6.2 MP/s | 71.21 ms | cinkscape 1.7× faster |
| `bezier.svg` | 640×400 | 7 | 0.007 ms | 50.65 ms | 7.14 ms | **57.79 ms** | 4.4 MP/s | 74.47 ms | cinkscape 1.3× faster |
| `stress.svg` (generated, 180 shapes) | 800×600 | 181 | 0.098 ms | 59.93 ms | 10.36 ms | **70.29 ms** | 6.8 MP/s | 147.65 ms | cinkscape 2.1× faster |

Notes on how to read this:

- cinkscape's total is the in-process parse + rasterise + PNG encode time. A
  cold CLI run (`cinkscape render file.svg -o out.png`) adds ~10–15 ms of
  process start on this machine, still below the `rsvg-convert` wall-clock
  numbers above (which include librsvg's own process start).
- `bezier.svg` is dominated by its thick round-capped strokes (each flattened
  segment becomes a quad plus join circles); `logo.svg` and `shapes.svg` are
  dominated by fills and text.
- The renderer is single-threaded, scalar C+ and deterministic: the same
  document always produces byte-identical PNG output.

## Editing throughput

101 operations (`add-rect` + 100 `move-raw`) in one `cinkscape edit` session,
including SVG load and save:

| Workload | Total | Per op |
| --- | ---: | ---: |
| 101 edit ops (load + apply + save) | 8.72 ms | **0.086 ms/op** |

## Parse throughput

| Document | Parse time |
| --- | ---: |
| `stress.svg` (180 shapes, 181 elements) | **0.106 ms/parse** |

## Fidelity against librsvg

`tests/cinkscape/test_cinkscape.py::RasterTest::test_reference_render_matches_librsvg`
renders both samples with cinkscape and `rsvg-convert` and compares every
second pixel (alpha composited over white):

| Sample | Mean absolute RGB difference (0–255) | Pixels with diff > 40 |
| --- | ---: | ---: |
| `shapes.svg` | 1.79 | 1.1 % |
| `bezier.svg` | 1.81 | 1.1 % |

The residual comes from the documented gaps: cinkscape strokes use round
joins/caps (SVG defaults are miter/butt) and text uses a built-in 5×7 bitmap
font instead of a font file.

## Release binary

| Metric | Value |
| --- | ---: |
| `apps/cinkscape/dist/cinkscape-macos-arm64` size | 220 KB |
| `--selftest` | 12/12 checks pass, ~14 ms including process start |
| Unit/integration/e2e tests | 74 tests, ~20 s |
