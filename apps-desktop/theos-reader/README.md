# theos-reader — fast reader

A fast text reader written in C+: the file is **memory-mapped**, a **paged line index** gives O(1) random access to any line, and each frame's visible lines are laid out into an **arena** reset every frame. Scroll with the wheel or keys, jump chapters with `n`/`p`, and search case-insensitively (`/` or the search field, Return for the next match).

| First page | Search highlight |
| --- | --- |
| ![theos-reader reading the sample book](../../docs/screenshots/theos-reader/theos-reader.png) | ![theos-reader search for fuzzy](../../docs/screenshots/theos-reader/theos-reader-search.png) |

## Why C+?

The index, layout, search and benchmark loop live in `src/theos_core.cp` (plain C in a `.cp` source compiled with the C+ driver, `--release`). The AppKit window is a custom `NSView` that draws the rows the C+ layout produced (`src/reader.m`), linked into the same binary. The alpha 0.3.3 analyzer cannot verify the mmap/arena owner lifetimes, so the driver runs with `--legacy-c`.

## How it works

* **mmap text** — `open` + `mmap(PROT_READ, MAP_PRIVATE)`; zero copies of the file.
* **Paged line index** — line descriptors `(offset, length)` live in 1024-line pages, so a 10M-line file is a linked list of pages with O(1) lookup by page number.
* **Chapters** — lines starting with `#`/`##` or `Chapter N` are indexed as chapters with their titles.
* **Arena-backed layout** — `theos_layout` resets a 16 KiB-page arena each frame and allocates one 24-byte row descriptor per visible line; the AppKit view draws them with truncation. No per-frame `malloc`.
* **Search** — case-insensitive scan over the mmap maps byte hits back to line numbers with a binary search over the line index.

## Usage

```sh
theos-reader <file>                          # open the reader window
theos-reader <file> --stats                  # bytes / lines / chapters
theos-reader <file> --chapters               # chapter list (line<TAB>title)
theos-reader <file> --search fuzzy           # matching lines
theos-reader <file> --bench-scroll [N]       # frame layout timing (default 20000 frames)
theos-reader <file> --selftest               # headless index/layout/TOC checks
```

Keys in the window: wheel/trackpad scroll, `Space`/`PageDown`/`j` down, `PageUp`/`k` up, `g`/`Home` top, `G`/`End` bottom, `n`/`p` next/previous chapter, `/` focus search, Return in search jumps to the next match.

## Build

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh          # -> bin/theos-reader and dist/theos-reader/theos-reader-macos-arm64
```

Linux: `./build.sh` builds the headless CLI (`--stats`, `--chapters`, `--search`, `--bench-scroll`, `--selftest`).
Windows: see `build.ps1` (GUI unsupported: AppKit shim; headless command documented).

## Tests

```sh
python3 -m pytest tests/theos-reader/test_theos_reader.py -q    # 9 tests
```

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27, arm64) with `benchmarks/theos-reader/bench.py` on `samples/sample.txt` (223,966 bytes, 1,439 lines, 25 chapters):

| Metric | Value |
| --- | --- |
| Release binary size | 97,488 bytes |
| Frame layout (42 visible rows, arena reset + layout, 20,000 frames) | 0.200 µs avg, 0.210 µs p95, 0.240 µs max |
| Layout throughput | ~210 million rows/s |
| Cold CLI open + mmap + index (5 runs) | 7.84 ms median |
| GUI cold start to window | 314 ms |
| Idle RSS | 122.6 MB |
| Idle CPU | 0.1 % |

See [benchmarks/theos-reader/results.md](../../benchmarks/theos-reader/results.md).
