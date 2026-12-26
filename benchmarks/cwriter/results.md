# cwriter benchmark results

Measured on the shared MacBook Pro (Apple silicon, arm64) with
`python3 benchmarks/cwriter/bench.py` (median of 5 runs per stage, 3 for PNG
render and pandoc). The machine was busy with other builds during the run, so
timings move by ~2× between runs; the numbers below are the first, least
contended session and the second session is quoted where it differs most.

Input: synthetic Markdown document, **189,146 bytes** — 600 sections with
headings, paragraphs containing bold/italic/underline runs, bullet lists and
tables. It converts to a **413,835-byte** `.cwd` document and paginates to
**115 A4 pages / 3,521 laid-out lines**.

| Stage | Median (session 1) | Median (session 2) | Throughput |
| --- | ---: | ---: | ---: |
| Markdown → `.cwd` (import + parse) | 45.44 ms | 57.72 ms | 4.2 MB/s |
| `.cwd` → Markdown | 266.64 ms | 206.97 ms | 0.7–0.9 MB/s |
| Markdown → HTML | 157.04 ms | 53.26 ms | 1.2–3.6 MB/s |
| Markdown → RTF | 78.19 ms | 72.58 ms | 2.4–2.6 MB/s |
| Layout / paginate (115 pages) | 961.42 ms | 1269.96 ms | 91–120 pages/s |
| Replace all (`layout` → `pagination`) | 68.85 ms | 157.95 ms | — |
| Render page 1 → PNG (796×1125) | 1,624.83 ms | 2,224.60 ms | 0.5–0.6 pages/s |
| Cold start (`--version`) | 14.97 ms | 13.34 ms | — |

Min/max over the 5 runs in session 1:

* Markdown → `.cwd`: 31.12 – 75.48 ms
* `.cwd` → Markdown: 179.94 – 296.84 ms
* Markdown → HTML: 55.92 – 221.73 ms
* Markdown → RTF: 32.31 – 92.16 ms
* Layout: 767.82 – 1,175.19 ms
* Replace all: 29.48 – 121.74 ms
* Render page 1: 1,418.81 – 1,635.21 ms
* Cold start: 8.68 – 16.50 ms

## Baseline comparison: pandoc

`pandoc -f markdown -t html` on the same input (median of 3):

| Session | cwriter md → HTML | pandoc md → HTML | cwriter relative |
| --- | ---: | ---: | --- |
| 1 | 157.04 ms | 7,189.72 ms | **faster** (0.02×) |
| 2 | 53.26 ms | 11,052.32 ms | **faster** (0.01×) |

pandoc is slower on this shared, contended machine; the comparison is a wall
clock measurement of both processes, not an algorithmic benchmark of the two
parsers.

## Notes

* Binary: `bin/cwriter` is 453,224 bytes (release build linking system SDL3).
* Rendering dominates because each glyph is rasterised into a glyph atlas on
  first use for every (face, size) pair; repeated renders in the same process
  (the GUI) reuse the atlas.
* Layout time scales linearly with the number of laid-out lines.
* Reproduce:

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
bash apps/cwriter/build.sh
python3 benchmarks/cwriter/bench.py
```
