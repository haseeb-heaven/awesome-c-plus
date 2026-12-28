# cplus-browser-agent benchmarks

`cplus-browser-agent` (Modern C+ port of `context-dot-dev/blood-browser`, at
`apps/cplus-browser-agent`) against the upstream `blood-browser` release
binary, measured on the same Mac with the same saved pages.

- Machine: Apple Silicon MacBook Pro, Apple M2 (arm64), macOS 27.2.1
- C+ build: C+ 0.4.0-alpha release build, `cplus-browser-agent 0.1.0`
  (`apps/cplus-browser-agent/dist/cplus-browser-agent-macos-arm64`, 741,328 bytes)
- Baseline: upstream `blood-browser 0.1.10` macOS arm64 release binary from
  <https://github.com/context-dot-dev/blood-browser/releases> (25,643,920 bytes)
- Measured: 2026-12-28 (07:34 UTC) with
  `python3 benchmarks/cplus-browser-agent/bench.py --reps 15 --crawl-reps 9`
  (machine load average 4.6 / 5.0 / 5.3 from other work during the run)

## Method

`bench.py` serves 14 saved HTML pages (`benchmarks/cplus-browser-agent/fixtures/`,
75 KB total) from a loopback HTTP server and drives both CLIs through the same
commands, one fresh process per page — the workload shape of upstream's
`bench/` crawl (N pages, wall time + peak RSS):

- **html** — `html URL` on all 14 pages (HTTP fetch, content decode, parse,
  DOM serialize). Median of 15 runs of the 14-page set.
- **text** — `text URL` on all 14 pages (fetch + text extraction). Median of 15 runs.
- **screenshot** — `screenshot URL -o out.png` at the default 1280x720 viewport
  (page p07). Median of 15 runs.
- **crawl** — breadth-first crawl from `/index.html`, following the links
  discovered in the `html` output, capped at 10 pages, `html` per page.
  Median of 9 runs.

Before timing, `html` and `text` output for every page is digest-checked
(SHA-256 after newline normalization) and the run aborts on any mismatch. Wall
time and peak child RSS come from `wait4` (`ru_maxrss`); RSS is the maximum
over the child processes of one run. The final screenshot PNG from both tools
is decoded to count painted (non-white) and dark ink pixels, so a blank image
would show up as `nonwhite: 0`.

## Output parity

| Check | Result |
| --- | --- |
| `html` output vs blood-browser (14 pages) | 14/14 identical SHA-256 |
| `text` output vs blood-browser (14 pages) | 14/14 identical SHA-256 |
| Crawl URL sequence discovered | identical (10 pages) |
| Screenshot dimensions | both 1280x720 |
| Screenshot pixels | both paint: C+ 108,703 non-white / 35,376 dark px (301,389 B PNG) vs blood-browser 80,942 / 27,220 (188,134 B) |

The screenshot PNGs are not byte-identical — the font rasterizer and
anti-aliasing differ — but both render the page content (background, boxes and
glyph ink); neither output is blank.

## Results

| Workload | Work | blood-browser (s) | cplus-browser-agent (s) | Verdict |
| --- | --- | ---: | ---: | --- |
| html | 14 pages, fetch + DOM serialize | 0.0637 | 0.1070 | C+ slower 1.7x |
| text | 14 pages, text extraction | 0.0677 | 0.1438 | C+ slower 2.1x |
| screenshot | 1280x720 PNG, one page | 0.0138 | 0.4574 | C+ slower 33x |
| crawl | 10 pages, link-following `html` | 0.0441 | 0.0774 | C+ slower 1.8x |
| **overall** | html + text + crawl | **0.1755** | **0.3282** | **C+ slower 1.9x** |

Overall = total wall time of the three parity-checked workloads (0.1755 s vs
0.3282 s, 1.87x slower, geometric mean 0.54). Including the screenshot
workload the all-four geometric mean is 0.26 (3.8x slower).

## Resources

| Metric | blood-browser | cplus-browser-agent |
| --- | ---: | ---: |
| Release binary | 24.5 MB (25,643,920 bytes) | 0.7 MB (741,328 bytes) |
| Peak RSS — html (14 pages) | 12.9 MB | 6.2 MB |
| Peak RSS — text (14 pages) | 14.5 MB | 6.3 MB |
| Peak RSS — screenshot | 29.4 MB | 296.8 MB |
| Peak RSS — crawl (10 pages) | 12.8 MB | 6.2 MB |
| CPU time — html (14 pages) | 0.0411 s | 0.0800 s |
| CPU time — crawl (10 pages) | 0.0284 s | 0.0574 s |
| Screenshot PNG (1280x720) | 188,134 bytes | 301,389 bytes |

## Verdict

**cplus-browser-agent is slower than upstream blood-browser on this Mac in
every measured workload.** Fetch + HTML serialization is 1.7x slower (7.6 ms
vs 4.6 ms per page), text extraction 2.1x slower (10.3 ms vs 4.8 ms per
page), the 10-page crawl 1.8x slower, and the overall result across the
parity-checked workloads is **C+ slower 1.9x**. The screenshot now paints the
page (background, boxes, text ink) and is **33x slower** than upstream's
painted render, with peak RSS about 10x higher because the C+ build scans and
loads system fonts per process. Because each page is a fresh process, process
startup is a large share of these per-page times.

Where the C+ port is ahead: it is **35x smaller on disk** (0.7 MB vs 24.5 MB)
and uses **about half the peak RSS** for html, text and crawl (6.2 MB vs
12.9 MB).

### Caveats

- The screenshot now renders real content — the C+ PNG paints 108,703
  non-white pixels including 35,376 dark ink pixels (previous build: 0
  non-white, all white). Pixel output is not byte-identical to upstream
  because rasterization/fonts differ; the benchmark measures wall time and
  PNG pixels, not a pixel-diff score.
- Timings are CLI wall time on a shared laptop that was also running other
  work: load average was 4.6 / 5.0 / 5.3 during this run. Medians of 15
  (html, text, screenshot) and 9 (crawl) repetitions; blood timings varied by
  up to ~30% between runs.
- Baseline is the current upstream release `v0.1.10` (newer than the `v0.1.1`
  pinned in `docs/plans/blood-browser-port.md`).

## Raw output

```json
{
  "machine": {
    "platform": "macOS-27.2.1-arm64-arm-64bit-Mach-O",
    "machine": "arm64",
    "processor": "arm"
  },
  "date": "2026-12-28T07:34:02Z",
  "blood": {
    "path": "/Users/haseeb-mir/.capy/work/blood-bin/blood-browser",
    "version": "blood-browser 0.1.10",
    "binary_bytes": 25643920
  },
  "cplus": {
    "path": "apps/cplus-browser-agent/dist/cplus-browser-agent-macos-arm64",
    "version": "cplus-browser-agent 0.1.0",
    "binary_bytes": 741328
  },
  "fixtures": {
    "pages": 14,
    "crawl_pages": 10,
    "crawl_parity": true
  },
  "digests": {
    "html": {
      "pages": 14,
      "match": 14,
      "mismatches": []
    },
    "text": {
      "pages": 14,
      "match": 14,
      "mismatches": []
    }
  },
  "screenshot_dims": {
    "blood": [1280, 720],
    "cplus": [1280, 720],
    "match": true
  },
  "workloads": {
    "html": {
      "blood": {"reps": 15, "wall_s": 0.0637, "peak_rss_mb": 12.9, "cpu_s": 0.0411, "pages": 14},
      "cplus": {"reps": 15, "wall_s": 0.107, "peak_rss_mb": 6.2, "cpu_s": 0.08, "pages": 14},
      "verdict": "C+ slower 1.7x",
      "ratio": 0.595
    },
    "text": {
      "blood": {"reps": 15, "wall_s": 0.0677, "peak_rss_mb": 14.5, "cpu_s": 0.046, "pages": 14},
      "cplus": {"reps": 15, "wall_s": 0.1438, "peak_rss_mb": 6.3, "cpu_s": 0.1026, "pages": 14},
      "verdict": "C+ slower 2.1x",
      "ratio": 0.471
    },
    "screenshot": {
      "blood": {
        "reps": 15,
        "wall_s": 0.0138,
        "peak_rss_mb": 29.4,
        "cpu_s": 0.0121,
        "png_dims": [1280, 720],
        "png_bytes": 188134,
        "png_pixels": {"pixels": 921600, "nonwhite": 80942, "dark": 27220}
      },
      "cplus": {
        "reps": 15,
        "wall_s": 0.4574,
        "peak_rss_mb": 296.8,
        "cpu_s": 0.422,
        "png_dims": [1280, 720],
        "png_bytes": 301389,
        "png_pixels": {"pixels": 921600, "nonwhite": 108703, "dark": 35376}
      },
      "verdict": "C+ slower 33.1x",
      "ratio": 0.03
    },
    "crawl": {
      "blood": {"reps": 9, "wall_s": 0.0441, "peak_rss_mb": 12.8, "cpu_s": 0.0284, "pages": 10},
      "cplus": {"reps": 9, "wall_s": 0.0774, "peak_rss_mb": 6.2, "cpu_s": 0.0574, "pages": 10},
      "verdict": "C+ slower 1.8x",
      "ratio": 0.57
    }
  },
  "geomean_ratio": 0.263,
  "overall": "C+ slower 3.8x"
}
```
