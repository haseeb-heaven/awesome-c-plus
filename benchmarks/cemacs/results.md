# cemacs benchmarks — measured results

Machine: Apple M2 (arm64), macOS 27.2.0 (Darwin 27.2.0), Python 3.15.3, C+ 0.3.3-alpha.
Binary: `apps/cemacs/dist/cemacs-macos-arm64` (release build, 241,848 bytes).
Reproduce with:

```bash
bash apps/cemacs/build.sh
python3 benchmarks/cemacs/bench.py
```

`bench.py` measures the real release binary through its non-interactive
`--script` / `--keys` driver and compares against a small Python reference
doing the same work. Numbers below are from one run on this machine; the
device is shared, so timings move by roughly ±30 % between runs.

| Metric | cemacs (C+) | Python reference | Notes |
| --- | --- | --- | --- |
| startup (`--version`) | 0.57 ms | 43.45 ms (`python3 -c pass`) | mean of 30 / 5 runs |
| open + edit + save (200 KB file) | 16.49 ms | 3.62 ms (read + write) | script open, insert text, save |
| insert 100 000 characters | 251.86 ms (0.38 MB/s, ~397 000 chars/s) | — | each character goes through the key engine and its undo group |
| incremental search (1 MB buffer, 12 chars per query, 100 queries, 37 hits) | 48.26 ms/query | 0.021 ms/query (`str.find` per prefix) | C+ uses a naıve byte scan; Python's `str.find` is SIMD `memchr`/two-way and is **faster** here |
| undo 2 000 edits | 10.36 ms (193 135 undo/s) | — | per-command undo groups |
| TUI frame render (120×40 grid) | 1.65 ms/frame (~607 fps) | — | 300 frames, includes plain-text dump of each frame |
| release binary size | 241 848 bytes (236 KiB) | — | standalone, no runtime dependencies |

## Comparison summary

- **Startup** is ~75× faster than starting a Python interpreter: cemacs is a
  small native binary with no runtime to initialise.
- **Open + edit + save** of a 200 KB file is slower than the Python reference
  (16.5 ms vs 3.6 ms): the editor copies the file into its buffer, records
  undo groups for the edit and runs the save hooks, while the Python reference
  only reads and writes the string.
- **Incremental search** is slower than Python's `str.find` on a 1 MB buffer:
  the search is a plain byte-wise scan re-run for every keystroke of the
  query (the same strategy GNU Emacs uses for interactive search). This is a
  known optimisation target, not a hidden cost.
- **Undo** replays inverse edit operations and runs at ~190 k undo/s.
- **Rendering** a full 120×40 cell grid (including the plain-text dump used by
  the benchmark) takes ~1.6 ms per frame, comfortably above 60 fps.

No number here is estimated: every row comes from `bench.py` output on the
machine above.
