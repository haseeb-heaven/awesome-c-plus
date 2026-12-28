# cplus-browser-agent benchmarks

`cplus-browser-agent` (Modern C+ port of `context-dot-dev/blood-browser`, at
`apps/cplus-browser-agent`) against the upstream `blood-browser` release
binary, measured on the same Mac with the same saved pages.

- Machine: Apple Silicon MacBook Pro, Apple M2 (arm64), macOS 27.2.1
- C+ build: C+ 0.4.0-alpha release build, `cplus-browser-agent 0.1.0`
  (`apps/cplus-browser-agent/dist/cplus-browser-agent-macos-arm64`, 741,280 bytes)
- Baseline: upstream `blood-browser 0.1.10` macOS arm64 release binary from
  <https://github.com/context-dot-dev/blood-browser/releases> (25,643,920 bytes)
- Measured: 2026-12-28 UTC with
  `python3 benchmarks/cplus-browser-agent/bench.py --reps 15 --crawl-reps 9`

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
over the child processes of one run.

## Output parity

| Check | Result |
| --- | --- |
| `html` output vs blood-browser (14 pages) | 14/14 identical SHA-256 |
| `text` output vs blood-browser (14 pages) | 14/14 identical SHA-256 |
| Crawl URL sequence discovered | identical (10 pages) |
| Screenshot dimensions | both 1280x720 |
| Screenshot pixels | **not yet equivalent** — the C+ PNG is blank (all white) in this Wave 1 build |

## Results

| Workload | Work | blood-browser (s) | cplus-browser-agent (s) | Verdict |
| --- | --- | ---: | ---: | --- |
| html | 14 pages, fetch + DOM serialize | 0.1315 | 0.2103 | C+ slower 1.6x |
| text | 14 pages, text extraction | 0.1643 | 0.2547 | C+ slower 1.6x |
| screenshot | 1280x720 PNG, one page | 0.0343 | 0.2841 | C+ slower 8.3x* |
| crawl | 10 pages, link-following `html` | 0.1190 | 0.1657 | C+ slower 1.4x |
| **overall** | html + text + crawl | **0.4148** | **0.6307** | **C+ slower 1.5x** |

*The screenshot number is time to emit a PNG, not a fair render comparison
today: the C+ PNG is blank (see the caveat below).

Overall = total wall time of the three parity-checked workloads (0.4148 s vs
0.6307 s, 1.51x slower); the geometric mean of the three per-workload ratios is
0.66 (1.5x slower). Including the current screenshot time the geometric mean is
0.43 (2.3x slower), but with a blank image that figure is not a render result.

## Resources

| Metric | blood-browser | cplus-browser-agent |
| --- | ---: | ---: |
| Release binary | 24.5 MB (25,643,920 bytes) | 0.7 MB (741,280 bytes) |
| Peak RSS — html (14 pages) | 12.9 MB | 6.2 MB |
| Peak RSS — text (14 pages) | 14.6 MB | 6.3 MB |
| Peak RSS — screenshot | 29.5 MB | 290.2 MB |
| Peak RSS — crawl (10 pages) | 12.9 MB | 6.2 MB |
| CPU time — html (14 pages) | 0.0804 s | 0.1371 s |
| CPU time — crawl (10 pages) | 0.0607 s | 0.1065 s |
| Screenshot PNG (1280x720) | 188,134 bytes | 36,968 bytes |

## Verdict

**cplus-browser-agent is slower than upstream blood-browser on this Mac in
every measured workload.** Fetch + HTML serialization is 1.6x slower (15.0 ms
vs 9.4 ms per page), text extraction 1.6x slower (18.2 ms vs 11.7 ms per
page), the 10-page crawl 1.4x slower, and the overall result across the
parity-checked workloads is **C+ slower 1.5x**. Because each page is a fresh
process, process startup is a large share of these per-page times.

Where the C+ port is ahead: it is **34x smaller on disk** (0.7 MB vs 24.5 MB)
and uses **about half the peak RSS** for html, text and crawl (6.2 MB vs
12.9 MB).

### Caveats

- **Screenshot is not yet a render comparison.** `screenshot` emits a valid
  1280x720 RGBA PNG, but every pixel is white in this Wave 1 build — even for
  `--html` with a red body background — while blood-browser paints the page
  text. Its peak RSS (290 MB vs 29.5 MB) and its 8.3x wall-time gap should be
  re-measured once the paint pipeline draws page content.
- Timings are CLI wall time on a laptop that was also running other work;
  medians of 15 (html, text, screenshot) and 9 (crawl) repetitions. Blood
  timings varied by up to ~30% between runs.
- Baseline is the current upstream release `v0.1.10` (newer than the `v0.1.1`
  pinned in `docs/plans/blood-browser-port.md`).

## Raw output

```json
{
  "date": "2026-12-28T07:00:46Z",
  "machine": "macOS-27.2.1-arm64-arm-64bit-Mach-O",
  "blood": "blood-browser 0.1.10",
  "cplus": "cplus-browser-agent 0.1.0",
  "binary_bytes": {
    "blood": 25643920,
    "cplus": 741280
  },
  "fixtures": {
    "pages": 14,
    "crawl_pages": 10,
    "crawl_parity": true
  },
  "digests": {
    "html": {
      "pages": 14,
      "match": 14
    },
    "text": {
      "pages": 14,
      "match": 14
    }
  },
  "screenshot_dims": {
    "blood": [
      1280,
      720
    ],
    "cplus": [
      1280,
      720
    ],
    "match": true
  },
  "workloads": {
    "html": {
      "blood": {
        "reps": 15,
        "wall_s": 0.1315,
        "peak_rss_mb": 12.9,
        "cpu_s": 0.0804,
        "pages": 14
      },
      "cplus": {
        "reps": 15,
        "wall_s": 0.2103,
        "peak_rss_mb": 6.2,
        "cpu_s": 0.1371,
        "pages": 14
      },
      "verdict": "C+ slower 1.6x",
      "ratio": 0.625
    },
    "text": {
      "blood": {
        "reps": 15,
        "wall_s": 0.1643,
        "peak_rss_mb": 14.6,
        "cpu_s": 0.0867,
        "pages": 14
      },
      "cplus": {
        "reps": 15,
        "wall_s": 0.2547,
        "peak_rss_mb": 6.3,
        "cpu_s": 0.1518,
        "pages": 14
      },
      "verdict": "C+ slower 1.6x",
      "ratio": 0.645
    },
    "screenshot": {
      "blood": {
        "reps": 15,
        "wall_s": 0.0343,
        "peak_rss_mb": 29.5,
        "cpu_s": 0.0237,
        "png_dims": [
          1280,
          720
        ],
        "png_bytes": 188134
      },
      "cplus": {
        "reps": 15,
        "wall_s": 0.2841,
        "peak_rss_mb": 290.2,
        "cpu_s": 0.2008,
        "png_dims": [
          1280,
          720
        ],
        "png_bytes": 36968
      },
      "verdict": "C+ slower 8.3x",
      "ratio": 0.121
    },
    "crawl": {
      "blood": {
        "reps": 9,
        "wall_s": 0.119,
        "peak_rss_mb": 12.9,
        "cpu_s": 0.0607,
        "pages": 10
      },
      "cplus": {
        "reps": 9,
        "wall_s": 0.1657,
        "peak_rss_mb": 6.2,
        "cpu_s": 0.1065,
        "pages": 10
      },
      "verdict": "C+ slower 1.4x",
      "ratio": 0.718
    }
  },
  "geomean_ratio_html_text_crawl": 0.661,
  "geomean_ratio_all_four": 0.433
}
```
