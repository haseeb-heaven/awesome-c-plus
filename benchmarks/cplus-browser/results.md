# cplus-browser benchmarks

`cplus-browser` (Modern C+ port of `poxk/Falco` 1.0.0, at `apps/cplus-browser`)
against the upstream Falco release binary, measured on the same Mac with the
same 14 fixture pages.

- Machine: Apple Silicon MacBook Pro, Apple M2 (arm64), macOS 27.2.1
- C+ build: C+ 0.4.0-alpha release build, `cplus-browser 0.1.0 (Falco 1.0.0 port, C+ 0.4.0)`
  (`apps/cplus-browser/dist/cplus-browser-macos-arm64`, 666,352 bytes)
- Baseline: upstream `falco 1.0.0` (`poxk/Falco`, commit `f0b4028`, the
  `legacy-html-parser` patched build used for the golden corpus,
  `~/.capy/work/falco-upstream/target/release/falco`, 6,858,288 bytes,
  SHA-256 `249e9381a0359561afe9c744d90bd8c797be1c3ea56a8684fce274da97061fd2`)
- Measured: 2026-12-28 (08:09 UTC) with
  `python3 benchmarks/cplus-browser/bench.py --reps 15`
  (shared laptop load average 4.48 / 4.22 / 4.48 before, 4.44 / 4.22 / 4.47
  mid-run, 3.52 / 4.00 / 4.37 after — other work was running during the run)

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
| Painted (non-blank) PNGs | 14/14 Falco, 13/14 cplus-browser (`svg.html` is blank) |
| Viewport dimensions | 8/14 identical; 6 pages differ in height (below) |
| cplus-browser determinism (`selectors.html`) | byte-identical SHA-256 across two renders |

The 6 height differences at the same `--width 800 --height 600` arguments:
flex.html 802 vs 600, forms.html 611 vs 625, grid.html 600 vs 654, nested-lists.html 600 vs 622, table.html 654 vs 888, typography.html 600 vs 686. Upstream grows the canvas when page content is taller than the
viewport; `cplus-browser` currently keeps the viewport height on most pages
(and overshoots on `flex.html`). This is the known layout-fidelity gap tracked
separately from this benchmark. `svg.html` renders a valid 800x600 PNG with 0
non-white pixels in `cplus-browser` (upstream paints the inline SVG), so this
build has a paint gap on the inline-SVG fixture.

The outputs are not byte-identical between the two engines (different layout,
font rasterization and PNG encoders): upstream writes 1.9–2.8 MB PNGs per page
while `cplus-browser` writes 14–50 KB PNGs. The benchmark measures end-to-end
render-to-PNG wall time and does not score pixel similarity.

## Results

| Workload | Work | Falco (s) | cplus-browser (s) | Verdict |
| --- | --- | ---: | ---: | --- |
| render | 14 pages at 800x600 to PNG | 0.3287 | 3.5148 | C+ slower 10.7x |

Per-page medians (ms, 15 runs each):

| Page | Falco (ms) | cplus-browser (ms) | C+ PNG dims | Non-white px (Falco / C+) |
| --- | ---: | ---: | --- | ---: |
| box-model.html | 22.8 | 244.2 | 800x600 | 279,922 / 222,213 |
| entities-unicode.html | 23.0 | 272.1 | 800x600 | 11,262 / 10,112 |
| flex.html | 22.8 | 294.7 | 800x802 (Falco 800x600) | 192,741 / 181,311 |
| floats-position.html | 22.9 | 262.5 | 800x600 | 177,577 / 156,067 |
| forms.html | 23.0 | 245.5 | 800x611 (Falco 800x625) | 43,032 / 2,872 |
| gradient-shadow.html | 23.2 | 251.7 | 800x600 | 103,847 / 103,769 |
| grid.html | 24.1 | 276.1 | 800x600 (Falco 800x654) | 253,910 / 101,683 |
| hello.html | 21.7 | 248.7 | 800x600 | 5,007 / 5,250 |
| malformed.html | 22.7 | 262.2 | 800x600 | 20,262 / 27,073 |
| nested-lists.html | 23.0 | 266.8 | 800x600 (Falco 800x622) | 18,656 / 18,723 |
| selectors.html | 22.9 | 259.7 | 800x600 | 59,649 / 58,780 |
| svg.html | 22.5 | 68.3 | 800x600 | 28,878 / 0 |
| table.html | 28.7 | 273.4 | 800x654 (Falco 800x888) | 387,558 / 178,649 |
| typography.html | 24.4 | 278.4 | 800x600 (Falco 800x686) | 490,960 / 231,040 |

## Resources

| Metric | Falco | cplus-browser |
| --- | ---: | ---: |
| Release binary | 6.5 MiB (6,858,288 bytes) | 0.64 MiB (666,352 bytes) |
| Peak RSS — 14-page render | 25.2 MB | 299.1 MB |
| CPU time — 14-page render | 0.2807 s | 3.0227 s |
| PNG size per 800x600 page | 1.9–2.8 MB | 14–50 KB |

## Verdict

**cplus-browser is slower than upstream Falco on this Mac in this render
workload: C+ slower 10.7x (0.3287 s vs 3.5148 s for 14 pages, about 23.5 ms vs
251 ms per page).** Peak RSS is about 12x higher (299.1 MB vs 25.2 MB), largely
because each fresh process loads and scans fonts, and the compiled binary is
10.3x smaller on disk (0.64 MiB vs 6.5 MiB). Each page is a fresh process, so
process startup is a large share of the per-page wall time on both sides.

### Caveats

- This compares render-to-PNG cost, not pixel-identical output: 6 fixtures
  differ in canvas height and `svg.html` renders blank in `cplus-browser`
  (see Output parity). The numbers should be read alongside those
  layout-fidelity gaps.
- Timings are CLI wall time on a shared laptop also running other work: load
  average was 3.5–4.5 during the run. Medians of 15 runs; individual Falco
  run totals ranged 0.321–0.349 s and cplus-browser totals 3.489–3.587 s.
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
      4.48,
      4.22,
      4.48
    ],
    "load_avg_mid": [
      4.44,
      4.22,
      4.47
    ],
    "load_avg_after": [
      3.52,
      4.0,
      4.37
    ]
  },
  "date": "2026-12-28T08:07:05Z",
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
    "path": "/Users/haseeb-mir/.capy/worktrees/jam_01MAXTEQVZC9MSVE0CZAMV11KT/repo/apps/cplus-browser/dist/cplus-browser-macos-arm64",
    "version": "cplus-browser 0.1.0 (Falco 1.0.0 port, C+ 0.4.0)",
    "binary_bytes": 666352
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
          "bytes": 19312,
          "sha256": "4a5df4940914aac04fd1946a7f97d1b99e1ae144898b335235ce94e4ff74d095",
          "nonwhite": 222213,
          "dark": 412,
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
          "bytes": 31751,
          "sha256": "acad200c0370091a765957abf39ee97d0e7e5a0fa5f70684202453fd31529ce6",
          "nonwhite": 10112,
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
            802
          ],
          "bytes": 32111,
          "sha256": "63f9b5b34dc6127553a603814ef01308f9ba1630b91e4c39dc903d73fa8d85b1",
          "nonwhite": 181311,
          "dark": 1266,
          "blank": false
        },
        "dims_match": false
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
          "bytes": 32212,
          "sha256": "3c7c228562181394c789003ad92efb2a28577d75fd64a68159e0c98f600d2d89",
          "nonwhite": 156067,
          "dark": 1830,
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
            611
          ],
          "bytes": 20467,
          "sha256": "4429428baf4f0964404be04898449148087486cb505cffb06087d4ed3a739b5d",
          "nonwhite": 2872,
          "dark": 978,
          "blank": false
        },
        "dims_match": false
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
          "bytes": 45536,
          "sha256": "821b389a0ff54d8e087b7cf63d5c158936487bf88b6a024de7a54d211a90e975",
          "nonwhite": 103769,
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
            600
          ],
          "bytes": 27410,
          "sha256": "f817cfc0d60e91a81129c8dcfcae90348d3b17bf0276fec681618acfeb39a92a",
          "nonwhite": 101683,
          "dark": 1005,
          "blank": false
        },
        "dims_match": false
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
          "bytes": 22350,
          "sha256": "3171add32e6e9f0b79d322fac9e19fc07198017fbd260d33d10791214f9e8bbe",
          "nonwhite": 5250,
          "dark": 823,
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
          "bytes": 49998,
          "sha256": "4f3850b8d1cd8b6445a11b2d31679a12478da2b7a3267b5014b7328bbc6bf519",
          "nonwhite": 27073,
          "dark": 6323,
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
            600
          ],
          "bytes": 30460,
          "sha256": "dccb4c0ad6b6bdda40d72821bf5f9cba78320c0178aa99affe3e8acf28ad912d",
          "nonwhite": 18723,
          "dark": 2427,
          "blank": false
        },
        "dims_match": false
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
          "bytes": 28251,
          "sha256": "64d5a4cc13d8ef1d3fb9b37aea45ff22b9f4c0b8a668fc76558fba818e485f6d",
          "nonwhite": 58780,
          "dark": 1337,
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
          "bytes": 13720,
          "sha256": "6722d39b183e9b2cfc03771f08657e32080d0d6b9b04eed7107a42d8500abe68",
          "nonwhite": 0,
          "dark": 0,
          "blank": true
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
            654
          ],
          "bytes": 35706,
          "sha256": "95cedfeb8ebe6ad33daf51de5d2181bd5d3185aa40a7c0d0d7a942fc6e7370ac",
          "nonwhite": 178649,
          "dark": 1250,
          "blank": false
        },
        "dims_match": false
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
            600
          ],
          "bytes": 37545,
          "sha256": "fea89a922b55f81f1a66ff8c63346ee731e9cc976d1c1cf7ca8a043e63385fc1",
          "nonwhite": 231040,
          "dark": 1002,
          "blank": false
        },
        "dims_match": false
      }
    ],
    "dims_match": 8,
    "dims_mismatch_pages": [
      "flex.html",
      "forms.html",
      "grid.html",
      "nested-lists.html",
      "table.html",
      "typography.html"
    ],
    "cplus_blank_pages": [
      "svg.html"
    ]
  },
  "determinism": {
    "page": "selectors.html",
    "identical": true,
    "sha256": "64d5a4cc13d8ef1d3fb9b37aea45ff22b9f4c0b8a668fc76558fba818e485f6d"
  },
  "workloads": {
    "render": {
      "falco": {
        "reps": 15,
        "pages": 14,
        "wall_s": 0.3287,
        "wall_s_all": [
          0.339,
          0.3273,
          0.3259,
          0.3356,
          0.3287,
          0.3377,
          0.3365,
          0.3261,
          0.3285,
          0.3488,
          0.3315,
          0.329,
          0.3212,
          0.3231,
          0.3226
        ],
        "peak_rss_mb": 25.2,
        "cpu_s": 0.2807,
        "per_page_median_ms": {
          "box-model.html": 22.8,
          "entities-unicode.html": 23.0,
          "flex.html": 22.8,
          "floats-position.html": 22.9,
          "forms.html": 23.0,
          "gradient-shadow.html": 23.2,
          "grid.html": 24.1,
          "hello.html": 21.7,
          "malformed.html": 22.7,
          "nested-lists.html": 23.0,
          "selectors.html": 22.9,
          "svg.html": 22.5,
          "table.html": 28.7,
          "typography.html": 24.4
        }
      },
      "cplus": {
        "reps": 15,
        "pages": 14,
        "wall_s": 3.5148,
        "wall_s_all": [
          3.5871,
          3.5023,
          3.504,
          3.5415,
          3.5016,
          3.4983,
          3.5554,
          3.5042,
          3.5148,
          3.5326,
          3.5671,
          3.5055,
          3.5398,
          3.5401,
          3.4885
        ],
        "peak_rss_mb": 299.1,
        "cpu_s": 3.0227,
        "per_page_median_ms": {
          "box-model.html": 244.2,
          "entities-unicode.html": 272.1,
          "flex.html": 294.7,
          "floats-position.html": 262.5,
          "forms.html": 245.5,
          "gradient-shadow.html": 251.7,
          "grid.html": 276.1,
          "hello.html": 248.7,
          "malformed.html": 262.2,
          "nested-lists.html": 266.8,
          "selectors.html": 259.7,
          "svg.html": 68.3,
          "table.html": 273.4,
          "typography.html": 278.4
        }
      },
      "ratio": 0.094,
      "verdict": "C+ slower 10.7x"
    }
  },
  "overall": "C+ slower 10.7x"
}
```
