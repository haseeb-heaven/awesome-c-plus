# cgimp benchmark results

Measured on this machine:

- **Apple Silicon MacBook Pro (arm64, macOS 27.2.1)**
- cgimp 1.0.0, C+ 0.3.3-alpha release build (`--release --default`, stb_image C
  object at `-O2`), SDL3 3.4.22 from Homebrew (GUI only)
- Baseline: **ImageMagick** (`magick`, Homebrew) performing the equivalent
  operation on the same input and writing the same output format
- Command: `python3 benchmarks/cgimp/bench.py --runs 5`

Method: each row is the **median of 5 runs** of a full process invocation
(`subprocess.run` wall time in Python, so process spawn + PNG decode + PNG
encode are included for every CLI row — both for cgimp and for `magick`). Peak
RSS is from `/usr/bin/time -l` (`maximum resident set size`). Inputs:
`apps/cgimp/samples/landscape.png` (960×600, 147,883 bytes) and a 1920×1080
upscale produced by cgimp itself. The GUI row runs
`cgimp gui sample.png --shot out.png` on SDL's dummy video driver
(`SDL_VIDEO_DRIVER=dummy`): process start → SDL init → font atlas bake → first
rendered frame → 1280×800 PNG written.

## Results

| Operation | cgimp | Peak RSS | ImageMagick baseline | Comparison |
| --- | ---: | ---: | ---: | --- |
| `--selftest` (77 checks) | 14.9 ms | 7.8 MB | — | — |
| `info --json` 960×600 | 23.5 ms | 12.1 MB | — | — |
| PNG decode + encode 960×600 (`convert`) | 47.6 ms | 12.8 MB | 148.5 ms | **3.1× faster** |
| Gaussian blur σ=2 960×600 | 99.5 ms | 21.6 MB | 1,070.2 ms | **10.8× faster** |
| Threshold 128 960×600 | 44.8 ms | 12.4 MB | 61.5 ms | **1.37× faster** |
| Grayscale 960×600 | 62.4 ms | 12.5 MB | 101.3 ms | **1.62× faster** |
| Resize 200% bilinear 960×600 → 1920×1200 | 322.5 ms | 31.4 MB | 728.5 ms | **2.26× faster** |
| Rotate 90° 960×600 | 58.8 ms | 12.8 MB | 279.1 ms | **4.7× faster** |
| Rotate 45° with resampling 960×600 | 134.0 ms | 23.2 MB | 378.7 ms | **2.8× faster** |
| Gaussian blur σ=3 1920×1080 | 275.8 ms | 62.3 MB | 7,766.5 ms | **28× faster** |
| JPEG encode quality 90 960×600 | 29.0 ms | 13.6 MB | 20.6 ms | **1.4× slower** |
| GUI cold start to first frame (dummy SDL driver) | 106.8 ms | — | — | — |

Release binary size: **385,912 bytes** (`apps/cgimp/dist/cgimp-macos-arm64`,
arm64, links system `libSDL3`).

## Notes

- The cgimp baseline numbers are dominated by startup and PNG codec time on the
  960×600 image; the pure filter work is small at that size. The 1920×1080 blur
  row shows the scaling behaviour: the separable gaussian kernel is O(n·σ) with
  a tight float inner loop, and it runs about 28× faster than ImageMagick's
  chain at σ=3.
- ImageMagick's JPEG encoder is faster than the vendored `stb_image_write`
  encoder: cgimp is **slower** by 8.4 ms (1.4×) on the 960×600 encode, so for
  JPEG-heavy batches `magick` is the better tool.
- `--selftest` exercises 77 assertions (colour parsing, blend maths, every
  filter, geometry, strokes, fill, layers, history, PNG/BMP/JPEG IO) in 14.9 ms,
  which makes it cheap enough to run on every build.
- The GUI row measures the SDL dummy driver so it is reproducible on CI without
  a display; a real macOS window adds WindowServer compositing on top of it.

## Reproduce

```sh
python3 benchmarks/cgimp/bench.py --runs 5          # Markdown table
python3 benchmarks/cgimp/bench.py --runs 5 --json   # machine-readable
```
