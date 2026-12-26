# cvi — benchmark results

Measured on this Apple Silicon MacBook Pro (Darwin 27.2.0, arm64), Python 3.15.3,
with the release build `apps/cvi/bin/cvi` (219,552 bytes). Reproduce with:

```sh
cd benchmarks/cvi && python3 bench.py
```

## Micro-benchmarks (`cvi --bench <case> --iters N`)

| Case | What it measures | Iterations | Per iteration | Derived |
| --- | --- | ---: | ---: | --- |
| open | `ed_init` + load a 10,000-line file | 200 | **0.717 ms** | ~14 M lines/s |
| motion | 200 `j`/`k` cursor moves across 10,000 lines | 2,000 | **7.67 µs** | 26.1 M key dispatches/s |
| insert | insert 40 characters + Esc | 300 | **16.19 µs** | 2.47 M chars/s |
| render | full 120×40 frame, C-like syntax highlighting | 500 | **136.69 µs** | **7,316 fps** |
| search | `n` next match for `/value_9999` on 10,000 lines | 300 | **9.83 ms** | wraps the whole file per call |
| substitute | `:%s/line/LINE/g` on 2,000 lines (+undo, reverse, undo) | 20 | **3.27 ms** | 612 k lines/s |
| save | write a 10,000-line file | 100 | **18.16 ms** | ~550 KB per write |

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
| spawn → open 10,000-line file → quit | 5.13 ms / **6.85 ms** | Vim 9.2 `vim -u NONE -es -c q` 18.16 ms / 24.98 ms | **0.27×** (cvi faster) |
| open → append a line (`Go…`) → `:wq` | **30.53 ms** | Vim 9.2 `-es -c 'normal! Go…' -c wq` 41.95 ms | **0.73×** (cvi faster) |

The Vim numbers use `-u NONE -es` (ex mode, no vimrc, no terminal UI), so they
are a favorable baseline — cvi is still faster here because it starts no
plugin/script runtime. **cvi is a smaller editor than Vim**: it has no syntax
files, no Vimscript, no plugin ecosystem, and its undo/redo is snapshot-based
(see `apps/cvi/README.md` for the honest gap list).

Raw run:

```text
open        bench open iters=200 total_us=143464 per_us=717.32 lines=10001
motion      bench motion iters=2000 total_us=15341 per_us=7.67 keys_per_sec=26073920
insert      bench insert iters=300 total_us=4856 per_us=16.19 chars_per_sec=2471170
render      bench render iters=500 total_us=68347 per_us=136.69 frames_per_sec=7315.6 screen=120x40
search      bench search iters=300 total_us=2948467 per_us=9828.22
substitute  bench substitute iters=20 total_us=65323 per_us=3266.15 lines=2000
save        bench save iters=100 total_us=1816176 per_us=18161.76 lines=10000
startup cvi (load 10k lines, quit):      min 5.13 ms  median 6.85 ms
startup vim -u NONE -es (same file, quit): min 18.16 ms  median 24.98 ms
ratio (cvi median / vim median): 0.27x
edit+save cvi (10k lines, append line, :wq): 30.53 ms
edit+save vim (same edit, -es):              41.95 ms
ratio: 0.73x
```
