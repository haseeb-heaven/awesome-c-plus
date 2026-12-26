# smoo benchmarks

Measured on **Apple Silicon MacBook Pro (M2, arm64, macOS 27)** with
`python3 benchmarks/smoo/bench.py` (see `results.json` for the raw numbers
and the host string). The harness generates a 500 KB and a 5 MB synthetic
text document (~87k lines), runs the release binary's `--bench` mode three
times per size (best run wins), and times a GUI launch of the 5 MB file.

| Metric | 500 KB | 5 MB |
| --- | ---: | ---: |
| Document size (bytes) | 500,270 | 5,000,261 |
| Lines | 8,795 | 87,403 |
| Open (load + piece table) | 0.6 ms | 8.9 ms |
| Insert per keystroke | 0.1 µs | 0.31 µs |
| Delete per keystroke | 0.8 µs | 1.1 µs |
| Find (count all matches + first hit) | 3.8 ms | 28.1 ms |
| Undo 200 edits | 0.04 ms | 0.04 ms |
| 200 randomised line lookups | 0.9 ms | 41.4 ms (includes one index rebuild) |
| Resident memory (RSS) | 10.6 MB | 22.9 MB |

Other measurements:

| Metric | Value |
| --- | ---: |
| Release binary size | 204 KiB |
| Headless core selftest | 12.6 ms (95 checks) |
| GUI launch to first window, 5 MB file | 1.21 s |

## What the numbers mean

* **Keystroke latency is flat** — inserting a character goes through the
  piece table: append to the add buffer (64 KiB chunks), split the piece,
  insert one piece, push one undo snapshot (~12 bytes per piece). Doc size
  only affects the line-index offset shift, so the measured 5 MB insert is
  0.31 µs; a full frame (draw 40 visible rows, layout, status) is ~1 ms.
* **Open is one linear pass** — read the file into the arena, fix the EOL
  style, build one piece; the line index is built lazily on first use.
* **Find** builds a case-folded copy of the document once per search and
  scans it with `memchr` + `memcmp`, counting every match so the find bar
  can show "3 of 12858". On the 5 MB sample that is ~28 ms; on the 500 KB
  sample ~4 ms.
* **Memory** is the file itself (original bytes + add buffer) plus the
  undo snapshots and the 8×8-core/M2 CoreText glyph atlas (~1 MB).
* The machine was shared while measuring (load average ~60 on 8 cores), so
  timings above are the best of three rounds.

## Compared to the previous smoo

The old smoo copied the whole document to a string on every frame, rebuilt
the line list by scanning the entire buffer per keystroke, and rendered
only a fixed 512-byte line buffer. On the same 5 MB file it was not usable
for editing; the rewrite keeps per-keystroke work O(pieces) and per-frame
work O(visible rows).
