# cvi — benchmark results

Measured on this Apple Silicon MacBook Pro (Darwin 27.2.0, arm64), Python 3.15.3,
with the release build `apps/cvi/bin/cvi` (219,600 bytes). Reproduce with:

```sh
cd benchmarks/cvi && python3 bench.py
```

## Micro-benchmarks (`cvi --bench <case> --iters N`)

| Case | What it measures | Iterations | Per iteration | Derived |
| --- | --- | ---: | ---: | --- |
| open | `ed_init` + load a 10,000-line file | 200 | **1.418 ms** | ~7 M lines/s |
| motion | 200 `j`/`k` cursor moves across 10,000 lines | 2,000 | **3.47 µs** | 57.7 M key dispatches/s |
| insert | insert 40 characters + Esc | 300 | **17.45 µs** | 2.29 M chars/s |
| render | full 120×40 frame, C-like syntax highlighting | 500 | **58.84 µs** | **16,995 fps** |
| search | `n` next match for `/value_9999` on 10,000 lines | 300 | **13.79 ms** | wraps the whole file per call |
| substitute | `:%s/line/LINE/g` on 2,000 lines (+undo, reverse, undo) | 20 | **2.03 ms** | ~985 k lines/s |
| save | write a 10,000-line file | 100 | **3.10 ms** | ~3.2 MB written per 1 ms-class op |

`bench.py` runs each case three times and keeps the fastest run. Numbers on
this shared laptop vary with load: repeated runs of the same binary moved
individual cases by up to ~2×, so treat the derived rates as the order of
magnitude rather than exact constants.

Notes:

- `render` is a full redraw of every cell (no diffing): 120×40 cells including
  status line, line-number gutter and per-line syntax lexing.
- `search` wraps around the entire 10,000-line file on each `n` because
  `value_9999` occurs once; that is the worst case for the scanner (a plain
  line-by-line regex scan, no index).
- `substitute` includes the snapshot undo cost (copy the 2,000-line buffer
  before changing it).

## Process-level timing (15 runs, min / median)

| Operation | cvi | baseline | ratio |
| --- | ---: | ---: | ---: |
| spawn → open 10,000-line file → quit | 4.69 ms / **6.05 ms** | Vim 9.2 `vim -u NONE -es -c q` 18.40 ms / 22.75 ms | **0.27×** (cvi faster) |
| open → append a line (`Go…`) → `:wq` | **9.87 ms** | Vim 9.2 `-es -c 'normal! Go…' -c wq` 32.44 ms | **0.30×** (cvi faster) |

The Vim numbers use `-u NONE -es` (ex mode, no vimrc, no terminal UI), so they
are a favorable baseline — cvi is still faster here because it starts no
plugin/script runtime. **cvi is a smaller editor than Vim**: it has no syntax
files, no Vimscript, no plugin ecosystem, and its undo/redo is snapshot-based
(see `apps/cvi/README.md` for the honest gap list).

Raw run:

```text
open        bench open iters=200 total_us=283540 per_us=1417.70 lines=10001
motion      bench motion iters=2000 total_us=6937 per_us=3.47 keys_per_sec=57661813
insert      bench insert iters=300 total_us=5235 per_us=17.45 chars_per_sec=2292264
render      bench render iters=500 total_us=29421 per_us=58.84 frames_per_sec=16994.7 screen=120x40
search      bench search iters=300 total_us=4137593 per_us=13791.98
substitute  bench substitute iters=20 total_us=40642 per_us=2032.10 lines=2000
save        bench save iters=100 total_us=310260 per_us=3102.60 lines=10000
startup cvi (load 10k lines, quit):      min 4.69 ms  median 6.05 ms
startup vim -u NONE -es (same file, quit): min 18.40 ms  median 22.75 ms
ratio (cvi median / vim median): 0.27x
edit+save cvi (10k lines, append line, :wq): 9.87 ms
edit+save vim (same edit, -es):              32.44 ms
ratio: 0.30x
```
