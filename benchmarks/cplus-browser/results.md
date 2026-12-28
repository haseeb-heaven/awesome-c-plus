# cplus-browser benchmarks

`cplus-browser` (Modern C+ port of `poxk/Falco` 1.0.0, at `apps/cplus-browser`)
against the upstream Falco release binary, measured on the same Mac with the
same 14 fixture pages.

- Machine: Apple Silicon MacBook Pro, Apple M2 (arm64), macOS 27.2.1
- C+ build: C+ 0.4.0-alpha release build, `cplus-browser 0.1.0 (Falco 1.0.0 port, C+ 0.4.0)`
  (`apps/cplus-browser/dist/cplus-browser-macos-arm64`, 720,944 bytes)
- Baseline: upstream `falco 1.0.0` (`poxk/Falco`, commit `f0b4028`, the
  `legacy-html-parser` patched build used for the golden corpus,
  `~/.capy/work/falco-upstream/target/release/falco`, 6,858,288 bytes,
  SHA-256 `249e9381a0359561afe9c744d90bd8c797be1c3ea56a8684fce274da97061fd2`)
- Measured: 2026-12-28 (12:25 UTC) with
  `python3 benchmarks/cplus-browser/bench.py --reps 15`
  (shared laptop load average 10.33 / 9.72 / 9.82 before, 11.77 / 10.06 / 9.94
  mid-run, 11.62 / 10.12 / 9.97 after — other work was running during the run)
- Changes since the previous measurement (`C+ slower 9.1x`, #173): #174
  interactive SDL3 window + browser chrome, #175 performance pass (fonts
  mmap'd, directory font scan, hash glyph cache, fast PNG encode), #176
  real-site fixes (network URL window fetch + numeric clamps); `develop` at
  `7c670e0`.

## Method

`bench.py` serves 14 saved HTML pages (`benchmarks/cplus-browser/fixtures/`,
the same fixtures used for the `tests/cplus-browser` golden corpus) from a
loopback HTTP server and renders every page to PNG at an 800x600 viewport —
one fresh process per page, the same CLI workflow a user runs:

- **render** — all 14 pages, headless PNG render. Median of 15 runs of the
  14-page set (15 warmup renders precede timing).

Both binaries are driven through their own CLI:

```
falco URL --width 800 --height 600 --out out.png
cplus-browser render URL --width 800 --height 600 -o out.png
```

Before timing, every rendered PNG is validated (PNG signature, IHDR
dimensions) and decoded to count painted (non-white) and dark ink pixels, so a
blank image shows up; `cplus-browser` output is also rendered twice on
`selectors.html` and required to be byte-identical (SHA-256). Wall time and
peak child RSS come from `wait4` (`ru_maxrss`); RSS is the maximum over the
child processes of one run, CPU time is the sum of user + system time.

## Output parity

| Check | Result |
| --- | --- |
| PNG outputs valid | 14/14 Falco, 14/14 cplus-browser |
| Painted (non-blank) PNGs | 14/14 Falco, 14/14 cplus-browser |
| Viewport dimensions | 14/14 identical to the golden Falco PNGs |
| cplus-browser determinism (`selectors.html`) | byte-identical SHA-256 across two renders |

The six previously mismatched canvases still match the golden Falco dimensions
(`flex.html` 800x600, `forms.html` 800x625, `grid.html` 800x654,
`nested-lists.html` 800x622, `table.html` 800x888, `typography.html` 800x686),
and `svg.html` paints its inline shapes (28,030 non-white pixels vs 28,878
in the golden). The #175 performance pass and #176 fixes did not change any
rendered output: the parity numbers below are identical to the #173 run.

Pixel and bounding-box comparison against the golden PNGs (outputs decoded to
RGB and compared pixel-by-pixel; bbox is the bounding box of non-white pixels):

| Page | Golden dims | C+ dims | Non-white px (golden / C+) | Bbox (golden) | Bbox (C+) | Max edge delta | Exact px match | Within ±16 |
| --- | --- | --- | ---: | --- | --- | ---: | ---: | ---: |
| box-model.html | 800x600 | 800x600 | 279,922 / 221,851 | 0,0–799,455 | 0,0–799,385 | 70 | 78.6% | 78.7% |
| entities-unicode.html | 800x600 | 800x600 | 11,262 / 10,099 | 16,59–741,476 | 16,67–573,458 | 168 | 96.3% | 96.7% |
| flex.html | 800x600 | 800x600 | 192,741 / 191,996 | 15,16–784,427 | 16,16–799,427 | 15 | 97.5% | 97.7% |
| floats-position.html | 800x600 | 800x600 | 177,577 / 173,750 | 16,16–783,491 | 16,16–795,351 | 140 | 42.1% | 86.2% |
| forms.html | 800x625 | 800x625 | 43,032 / 43,777 | 16,59–783,608 | 16,67–783,608 | 8 | 96.8% | 97.5% |
| gradient-shadow.html | 800x600 | 800x600 | 103,847 / 103,771 | 20,20–409,509 | 4,20–399,499 | 16 | 76.8% | 85.3% |
| grid.html | 800x654 | 800x654 | 253,910 / 257,291 | 16,16–705,638 | 16,16–695,637 | 10 | 92.2% | 92.3% |
| hello.html | 800x600 | 800x600 | 5,007 / 5,282 | 24,25–445,111 | 24,33–453,115 | 8 | 98.3% | 98.4% |
| malformed.html | 800x600 | 800x600 | 20,262 / 27,201 | 16,59–799,387 | 16,67–564,469 | 235 | 91.3% | 91.7% |
| nested-lists.html | 800x622 | 800x622 | 18,656 / 18,726 | 18,59–187,601 | 18,67–194,601 | 8 | 97.3% | 97.6% |
| selectors.html | 800x600 | 800x600 | 59,649 / 59,510 | 16,16–783,523 | 16,16–783,523 | 0 | 98.0% | 98.2% |
| svg.html | 800x600 | 800x600 | 28,878 / 28,030 | 26,26–349,207 | 27,27–348,206 | 1 | 99.8% | 99.8% |
| table.html | 800x888 | 800x888 | 387,558 / 387,398 | 16,22–495,855 | 16,22–495,855 | 0 | 95.8% | 96.0% |
| typography.html | 800x686 | 800x686 | 490,960 / 490,960 | 20,20–779,665 | 20,20–779,665 | 0 | 95.6% | 96.4% |

Across the 14 pages, 89.7% of pixels are byte-identical to the golden
Falco render on average (range 42.1%–99.8%), and 93.8% are within
±16/255 per channel (range 78.7%–99.8%). 4/14 bounding boxes match within
2 px; 10/14 within 16 px; the larger deltas (`entities-unicode.html`,
`floats-position.html`, `malformed.html`, `box-model.html`) reflect remaining
text-wrap and box-geometry differences, not canvas dimensions.

The outputs are still not byte-identical between the two engines (different
font rasterization, anti-aliasing and PNG encoders): upstream writes 1.9–2.8
MB PNGs per page while `cplus-browser` writes 14–49 KB PNGs. The benchmark
measures end-to-end render-to-PNG wall time alongside the parity numbers
above.

## Results

| Workload | Work | Falco (s) | cplus-browser (s) | Verdict |
| --- | --- | ---: | ---: | --- |
| render | 14 pages at 800x600 to PNG | 0.3826 | 0.9365 | C+ slower 2.4x |

Per-page medians (ms, 15 runs each):

| Page | Falco (ms) | cplus-browser (ms) | C+ PNG dims | Non-white px (Falco / C+) |
| --- | ---: | ---: | --- | ---: |
| box-model.html | 25.4 | 70.5 | 800x600 | 279,922 / 221,851 |
| entities-unicode.html | 27.0 | 70.7 | 800x600 | 11,262 / 10,099 |
| flex.html | 27.7 | 65.3 | 800x600 | 192,741 / 191,996 |
| floats-position.html | 26.9 | 68.3 | 800x600 | 177,577 / 173,750 |
| forms.html | 26.3 | 69.3 | 800x625 | 43,032 / 43,777 |
| gradient-shadow.html | 25.5 | 68.8 | 800x600 | 103,847 / 103,771 |
| grid.html | 26.2 | 70.4 | 800x654 | 253,910 / 257,291 |
| hello.html | 24.4 | 61.6 | 800x600 | 5,007 / 5,282 |
| malformed.html | 25.6 | 66.2 | 800x600 | 20,262 / 27,201 |
| nested-lists.html | 24.5 | 61.5 | 800x622 | 18,656 / 18,726 |
| selectors.html | 24.7 | 65.0 | 800x600 | 59,649 / 59,510 |
| svg.html | 26.1 | 39.4 | 800x600 | 28,878 / 28,030 |
| table.html | 31.7 | 80.9 | 800x888 | 387,558 / 387,398 |
| typography.html | 27.3 | 71.9 | 800x686 | 490,960 / 490,960 |

## Resources

| Metric | Falco | cplus-browser |
| --- | ---: | ---: |
| Release binary | 6.5 MiB (6,858,288 bytes) | 0.69 MiB (720,944 bytes) |
| Peak RSS — 14-page render | 25.2 MB | 26.2 MB |
| CPU time — 14-page render | 0.2603 s | 0.8097 s |
| PNG size per 800x600 page | 1.9–2.8 MB | 14–49 KB |

## Verdict

**cplus-browser is slower than upstream Falco on this Mac in this render
workload: C+ slower 2.4x (0.3826 s vs 0.9365 s for 14 pages, about
27.3 ms vs 66.9 ms per page).** The #175 performance pass cut
render time from 2.9442 s to 0.9365 s and peak RSS from 250.1 MB to
26.2 MB, so memory is now on par with Falco (25.2 MB) and the compiled binary is
9.5x smaller on disk (0.69 MiB vs 6.5 MiB). Each page is a fresh process, so
process startup is a large share of the per-page wall time on both sides.

### Caveats

- Timings are CLI wall time on a shared laptop also running other work: load
  average was 9.7–11.8 during the run (higher than the previous run's
  6.7–8.5). Medians of 15 runs; individual Falco run totals ranged
  0.3415–0.4723 s and cplus-browser totals
  0.8744–1.0671 s.
- This compares render-to-PNG cost, not pixel-identical output: canvas
  dimensions match all 14 goldens and every page paints, but per-page pixel
  agreement averages 89.7% exact (see Output parity).
- The baseline is the patched upstream `falco 1.0.0` build (`f0b4028` with
  `legacy-html-parser`, matching the golden corpus); the patch only restores
  HTML parsing for non-SVG pages so upstream renders the fixtures non-blank.

## Raw output

```json
{
  "machine": {
    "platform": "macOS-27.2.1-arm64-arm-64bit-Mach-O",
    "machine": "arm64",
    "processor": "arm",
    "cpu_brand": "Apple M2",
    "load_avg_before": [
      10.33,
      9.72,
      9.82
    ],
    "load_avg_mid": [
      11.77,
      10.06,
      9.94
    ],
    "load_avg_after": [
      11.62,
      10.12,
      9.97
    ]
  },
  "date": "2026-12-28T12:25:50Z",
  "viewport": {
    "width": 800,
    "height": 600
  },
  "falco": {
    "path": "/Users/haseeb-mir/.capy/work/falco-upstream/target/release/falco",
    "version": "falco 1.0.0",
    "binary_bytes": 6858288
  },
  "cplus": {
    "path": "/Users/haseeb-mir/.capy/worktrees/jam_01MAY9B8QK67E3MMRQT0XPF5HY/repo/apps/cplus-browser/dist/cplus-browser-macos-arm64",
    "version": "cplus-browser 0.1.0 (Falco 1.0.0 port, C+ 0.4.0)",
    "binary_bytes": 720944
  },
  "fixtures": {
    "pages": 14
  },
  "outputs": {
    "pages": [
      {
        "page": "box-model.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "0bfe8e431b093210f821f7d7b8cd324317a2520143abfa00f4d2d2a644f0efe7",
          "nonwhite": 279922,
          "dark": 461,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 19610,
          "sha256": "147ea51881a2ebd899f400bae61cf521802123e01d8d83947a0b0b8cce1cca7e",
          "nonwhite": 221851,
          "dark": 482,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "entities-unicode.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "3189f179b6ed48db7bcd685bbdb2b2618fdd81e53e74ae3a38066d276a506b16",
          "nonwhite": 11262,
          "dark": 3346,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 30715,
          "sha256": "3c3e17a01489a34a03c91d9f284ba72ae9276403d83dba6d044bb25636cdaec6",
          "nonwhite": 10099,
          "dark": 3624,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "flex.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "64a55ae3ec05aef72dca7cf4909a4f71bd7426ea85f7d0e7ddadbb9712a43d5a",
          "nonwhite": 192741,
          "dark": 713,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 22107,
          "sha256": "82c70995ed7a1f7decfea651668c66e5dad71e948e8eeded0dde62cb6717ca1b",
          "nonwhite": 191996,
          "dark": 912,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "floats-position.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "3e7985a1385518b769a208757ad689fe9e3dc83f4f4bb82e3308cd7cb96f0596",
          "nonwhite": 177577,
          "dark": 1807,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 31331,
          "sha256": "c869e5eb8094092973bacf3a7024adc828e0645d0d950565f0810f20cd00a21a",
          "nonwhite": 173750,
          "dark": 1978,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "forms.html",
        "falco": {
          "dims": [
            800,
            625
          ],
          "bytes": 2000843,
          "sha256": "8c31a8653a63ea3b62704bb0f47f7b1a9009a8d2d79ea353b9d47b6cdbf5be02",
          "nonwhite": 43032,
          "dark": 1075,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            625
          ],
          "bytes": 28121,
          "sha256": "f679387cea2a295f6b9f2b08f0e92eeafc206470a48266715d9e4fc81453b953",
          "nonwhite": 43777,
          "dark": 1294,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "gradient-shadow.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "ec05cdb77b05f25ce27d4b103990b8b84194601989c3a01808d8d1679799cdcb",
          "nonwhite": 103847,
          "dark": 204,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 45189,
          "sha256": "97e2e1c74bc7b720e6fa94f6731281ac4b09ebd62fa02df94a3d18f9af65510b",
          "nonwhite": 103771,
          "dark": 201,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "grid.html",
        "falco": {
          "dims": [
            800,
            654
          ],
          "bytes": 2093677,
          "sha256": "ff3f1a1ac7282caee145c40d44810649cfd22e3bfb13847ce32089ac31d85f4e",
          "nonwhite": 253910,
          "dark": 721,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            654
          ],
          "bytes": 25533,
          "sha256": "537034254a9aff356a770edb2b502d1a8c23c749f76121850e81ca5e9ca91c9e",
          "nonwhite": 257291,
          "dark": 1005,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "hello.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "a5d5307b148e70e984643699d620405b6a33e674af88e2a3fc16b96759918802",
          "nonwhite": 5007,
          "dark": 623,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 21301,
          "sha256": "c3e855414f2e14ebc339fe54fb41604f63a9e8019f8e72217b18f6865f60b537",
          "nonwhite": 5282,
          "dark": 606,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "malformed.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "b297f2425806f5dcffecd319f8243d7ca39d5fa5a2a89ea642ac5be592c898f2",
          "nonwhite": 20262,
          "dark": 10972,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 48852,
          "sha256": "b0476e65004f0e4537ab9fad74aca446564f353efb1cc2f0371753d8c081ca61",
          "nonwhite": 27201,
          "dark": 6384,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "nested-lists.html",
        "falco": {
          "dims": [
            800,
            622
          ],
          "bytes": 1991240,
          "sha256": "359e9cf9be300bbaa0588d50133439cc90d8657fdd426a9e27adb2e20557485b",
          "nonwhite": 18656,
          "dark": 2188,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            622
          ],
          "bytes": 30267,
          "sha256": "b7dacb2fc6297147043ff9167c96b34830b510e1ba2c9df2867cdf72af9dea72",
          "nonwhite": 18726,
          "dark": 2440,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "selectors.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "4ab3a2c298b8bb13c6d50d90c0ac3418dbaf79f6ae94a69cb3203cae0ec8f754",
          "nonwhite": 59649,
          "dark": 749,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 28281,
          "sha256": "5fc4187be15da1de20151784e6ef5834483f610c27d9416b1bc48867bd86e6d1",
          "nonwhite": 59510,
          "dark": 1102,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "svg.html",
        "falco": {
          "dims": [
            800,
            600
          ],
          "bytes": 1920813,
          "sha256": "93dbecb4d02c9544327a7a37cbf592f79ab69a2b51e581e468f79a9306145e52",
          "nonwhite": 28878,
          "dark": 1025,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            600
          ],
          "bytes": 14776,
          "sha256": "f3a9f8bdfc95448514ce14d31d021b6716cbcbf6fbee6f9898f4c9112109c28f",
          "nonwhite": 28030,
          "dark": 756,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "table.html",
        "falco": {
          "dims": [
            800,
            888
          ],
          "bytes": 2842771,
          "sha256": "af1948f6285a2f2b462c684f4fd1d9a22ea7337fe0452dbd08cc1f2e9e67404f",
          "nonwhite": 387558,
          "dark": 1673,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            888
          ],
          "bytes": 43736,
          "sha256": "a62f66873e8d0966832f14cf6fd2d08333ca739fffe9f8e2d017637467c870c0",
          "nonwhite": 387398,
          "dark": 1871,
          "blank": false
        },
        "dims_match": true
      },
      {
        "page": "typography.html",
        "falco": {
          "dims": [
            800,
            686
          ],
          "bytes": 2196119,
          "sha256": "8bae90f4eed03bea1870a62c5a558b0fe0763316625e1049e5658e086630aef7",
          "nonwhite": 490960,
          "dark": 939,
          "blank": false
        },
        "cplus": {
          "dims": [
            800,
            686
          ],
          "bytes": 39483,
          "sha256": "8749a07ea55b18bd1ff7ad1bd0aa2aecabe771b5353829ac6c72433ec6fc2c8f",
          "nonwhite": 490960,
          "dark": 1002,
          "blank": false
        },
        "dims_match": true
      }
    ],
    "dims_match": 14,
    "dims_mismatch_pages": [],
    "cplus_blank_pages": []
  },
  "determinism": {
    "page": "selectors.html",
    "identical": true,
    "sha256": "5fc4187be15da1de20151784e6ef5834483f610c27d9416b1bc48867bd86e6d1"
  },
  "workloads": {
    "render": {
      "falco": {
        "reps": 15,
        "pages": 14,
        "wall_s": 0.3826,
        "wall_s_all": [
          0.4232,
          0.4723,
          0.422,
          0.4004,
          0.3826,
          0.344,
          0.3493,
          0.3548,
          0.3415,
          0.3466,
          0.4423,
          0.4456,
          0.3941,
          0.3785,
          0.3686
        ],
        "peak_rss_mb": 25.2,
        "cpu_s": 0.2603,
        "per_page_median_ms": {
          "box-model.html": 25.4,
          "entities-unicode.html": 27.0,
          "flex.html": 27.7,
          "floats-position.html": 26.9,
          "forms.html": 26.3,
          "gradient-shadow.html": 25.5,
          "grid.html": 26.2,
          "hello.html": 24.4,
          "malformed.html": 25.6,
          "nested-lists.html": 24.5,
          "selectors.html": 24.7,
          "svg.html": 26.1,
          "table.html": 31.7,
          "typography.html": 27.3
        }
      },
      "cplus": {
        "reps": 15,
        "pages": 14,
        "wall_s": 0.9365,
        "wall_s_all": [
          1.0212,
          0.8744,
          0.8749,
          0.9047,
          0.9158,
          1.0671,
          0.9163,
          0.9365,
          1.0242,
          1.0558,
          1.0619,
          0.8979,
          0.8953,
          0.9752,
          0.9438
        ],
        "peak_rss_mb": 26.2,
        "cpu_s": 0.8097,
        "per_page_median_ms": {
          "box-model.html": 70.5,
          "entities-unicode.html": 70.7,
          "flex.html": 65.3,
          "floats-position.html": 68.3,
          "forms.html": 69.3,
          "gradient-shadow.html": 68.8,
          "grid.html": 70.4,
          "hello.html": 61.6,
          "malformed.html": 66.2,
          "nested-lists.html": 61.5,
          "selectors.html": 65.0,
          "svg.html": 39.4,
          "table.html": 80.9,
          "typography.html": 71.9
        }
      },
      "ratio": 0.409,
      "verdict": "C+ slower 2.4x"
    }
  },
  "overall": "C+ slower 2.4x"
}
```
