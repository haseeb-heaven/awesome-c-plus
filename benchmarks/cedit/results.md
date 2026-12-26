# cedit benchmark results

Machine: Darwin 27.2.0, Python 3.15.3, C+ 0.3.3-alpha release binary (`apps/cedit/dist/cedit-macos-arm64`).
Run `python3 benchmarks/cedit/bench.py --write` to regenerate this file.

Workload: headless Markdown -> self-contained HTML export (`cedit --export in.md out.html`) compared with `pandoc -f gfm -t html -s in.md -o out.html` on the same input. Each cell is the median of 10 runs (5 for the large file) after one warm-up, wall time of the whole process.

| Input | Source bytes | cedit (C+) ms | cedit HTML bytes | pandoc ms | pandoc HTML bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| demo.md | 756 | 6.78 | 4,522 | 40.12 | 9,658 |
| large.md (40x fixture) | 30,320 | 6.27 | 65,012 | 171.11 | 113,029 |

Verdict: cedit exports 5.92x faster than pandoc on the checked-in fixture and 27.28x faster on the 40x document; cedit is a focused Markdown editor's export path (source + preview + HTML) while pandoc is a general document converter, so this is a reference point rather than an equivalent-feature comparison.

The exported HTML is checked for real output (`<h1` and closing `</html>`).
