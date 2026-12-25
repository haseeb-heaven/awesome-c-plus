# apps-desktop + games-3d — C+ vs the original stack

Measured on this Apple Silicon MacBook Pro (arm64, macOS 27.2.1) with the C+ v0.3.3-alpha
release binaries built by each project's `build.sh`; baselines are Python 3.9.6 (Xcode CLT) /
3.15.3, Node.js 26.15.1 (V8), Swift 6.4.4 and macOS Spotlight. Raw rows:
[`rows-desktop-games.json`](rows-desktop-games.json); harness: [`measure.py`](measure.py).

> **Load caveat.** The shared machine was under heavy load from other worker threads while these
> numbers were taken (load average varied between 7 and 40). Compute results therefore use CPU time
> (`user+sys` per work unit, microsecond-resolution `getrusage` deltas, median of 3 runs); latency
> results (cold CLI query, GUI cold start) are wall-clock medians (5–7 runs) and are noisier.

## Comparison table

| Name | Binary Size | RAM Usage | Disk Usage | C+ Faster/Slower |
| --- | --- | --- | --- | --- |
| [smoo](../smoo/results.md) | 121 KB vs 198 KB python3 + Tk script (1.6x smaller) | 84.2 MB vs 65.2 MB (1.3x more) | 121 KB vs 23.7 MB (201x smaller) | 1.13x faster (GUI startup) |
| [red-browser](../red-browser/results.md) | 99 KB vs 60 KB Swift app binary (1.7x bigger) | 74.0 MB vs 110.2 MB (1.5x less) | 99 KB vs 4.4 MB (45x smaller) | 1.56x faster (GUI startup) |
| [macos-launcher](../macos-launcher/results.md) | 119 KB vs 214 KB mdfind (1.8x smaller) | 17.5 MB vs 3.5 MB (5.0x more) | 119 KB vs 2.2 MB (19x smaller) | 11.91x faster (cold CLI query) |
| [theos-reader](../theos-reader/results.md) | 121 KB vs 199 KB python3 + reader script (1.6x smaller) | 17.6 MB vs 16.6 MB (1.1x more) | 121 KB vs 23.7 MB (201x smaller) | 7.02x faster (frame layout) |
| [sewing-pattern](../sewing-pattern/results.md) | 139 KB vs 200 KB python3 + cloth script (1.4x smaller) | 17.4 MB vs 9.5 MB (1.8x more) | 139 KB vs 23.7 MB (175x smaller) | 18.99x faster (solver step) |
| [doom-cplus](../doom-cplus/results.md) | 334 KB vs 33 KB node launcher (10.2x bigger) | 19.7 MB vs 50.1 MB (2.5x less) | 334 KB vs 58.3 MB (179x smaller) | 0.94x slower — C+ is slower here (ms/frame) |
| [last-drop](../last-drop/results.md) | 971 KB vs 33 KB node launcher (29.5x bigger) | 19.7 MB vs 51.8 MB (2.6x less) | 971 KB vs 58.3 MB (62x smaller) | 1.64x faster (ms/frame) |
| [formula-cplus](../formula-cplus/results.md) | 330 KB vs 33 KB node launcher (10.2x bigger) | 19.9 MB vs 58.0 MB (2.9x less) | 330 KB vs 58.3 MB (181x smaller) | 0.51x slower — C+ is slower here (ms/frame) |
| [marrow-diorama](../marrow-diorama/results.md) | 304 KB vs 33 KB node launcher (10.2x bigger) | 20.3 MB vs 51.2 MB (2.5x less) | 304 KB vs 58.3 MB (196x smaller) | 1.60x faster (ms/frame) |
| [crow-flock](../crow-flock/results.md) | 311 KB vs 33 KB node launcher (10.2x bigger) | 17.6 MB vs 49.0 MB (2.8x less) | 311 KB vs 58.3 MB (192x smaller) | 1.09x faster (ms/frame) |
| [raylib-cplus](../raylib-cplus/results.md) | 1.4 MB vs 33 KB node launcher (29.5x bigger) | 16.7 MB vs 44.7 MB (2.7x less) | 1.4 MB vs 58.3 MB (42x smaller) | 1.47x faster (Mandelbrot render) |

## Per-project results

- **smoo** — Open a 150 KB text file; cold GUI start (launch -> window ready) and idle RSS after 2.5 s. C+ **160.95 ms** vs Python 3.9 + Tkinter text editor **181.51 ms** → **1.13x faster**. RAM 84.2 MB vs 65.2 MB; binary 121 KB vs baseline footprint 23.7 MB (201x smaller on disk).
- **red-browser** — Open local home.html; cold GUI start (launch -> window ready), idle RSS after 5 s. C+ **169.98 ms** vs Swift 6.4 AppKit + WKWebView (WebKit) app **265.40 ms** → **1.56x faster**. RAM 74.0 MB vs 110.2 MB; binary 99 KB vs baseline footprint 4.4 MB (45x smaller on disk).
- **macos-launcher** — Cold CLI query for 'chr' across installed applications (process start + scan + rank). C+ **14.47 ms** vs macOS Spotlight (mdfind CLI) **172.39 ms** → **11.91x faster**. RAM 17.5 MB vs 3.5 MB; binary 119 KB vs baseline footprint 2.2 MB (19x smaller on disk).
- **theos-reader** — Layout 42 visible rows per frame over a 224 KB / 1,439-line text file (CPU ms per frame). C+ **2.93 µs** vs Python 3.9 line-index + 42-row layout baseline **20.53 µs** → **7.02x faster**. RAM 17.6 MB vs 16.6 MB; binary 121 KB vs baseline footprint 23.7 MB (201x smaller on disk).
- **sewing-pattern** — One cloth solver step: 384 particles, 1,418 constraints, 8 iterations. C+ **406.17 µs** vs Pure-Python 3.15 cloth solver (same algorithm) **7713.67 µs** → **18.99x faster**. RAM 17.4 MB vs 9.5 MB; binary 139 KB vs baseline footprint 23.7 MB (175x smaller on disk).
- **doom-cplus** — 960x600 software raycaster, 600 fixed-step frames (CPU ms per frame). C+ **4.50 ms** vs Node.js 26 (V8) port of the raycast wall+floor pass **4.24 ms** → **0.94x slower — C+ is slower here**. RAM 19.7 MB vs 50.1 MB; binary 334 KB vs baseline footprint 58.3 MB (179x smaller on disk).
- **last-drop** — 960x600 raycast arena + 3-boss simulation, 600 frames (CPU ms per frame). C+ **5.44 ms** vs Node.js 26 (V8) port of the raycast wall+floor pass **8.93 ms** → **1.64x faster**. RAM 19.7 MB vs 51.8 MB; binary 971 KB vs baseline footprint 58.3 MB (62x smaller on disk).
- **formula-cplus** — 960x600 top-down track + 20-car render, 600 frames (CPU ms per frame). C+ **2.51 ms** vs Node.js 26 (V8) port of the top-down track+car render **1.27 ms** → **0.51x slower — C+ is slower here**. RAM 19.9 MB vs 58.0 MB; binary 330 KB vs baseline footprint 58.3 MB (181x smaller on disk).
- **marrow-diorama** — 480x300 voxel DDA raytrace upscaled 2x to 960x600, 300 frames (CPU ms per frame). C+ **30.72 ms** vs Node.js 26 (V8) port of the voxel DDA raytrace **49.07 ms** → **1.60x faster**. RAM 20.3 MB vs 51.2 MB; binary 304 KB vs baseline footprint 58.3 MB (196x smaller on disk).
- **crow-flock** — 2048 boids with spatial hash grid, 1000 fixed 1/60 s steps (CPU ms per frame). C+ **0.94 ms** vs Node.js 26 (V8) baseline.mjs - same grid algorithm **1.03 ms** → **1.09x faster**. RAM 17.6 MB vs 49.0 MB; binary 311 KB vs baseline footprint 58.3 MB (192x smaller on disk).
- **raylib-cplus** — Mandelbrot 320x240 at max_iter 128 (ms per render). C+ **4.06 ms** vs Node.js 26 (V8) Mandelbrot kernel **5.96 ms** → **1.47x faster**. RAM 16.7 MB vs 44.7 MB; binary 1.4 MB vs baseline footprint 58.3 MB (42x smaller on disk).

## Method

**Hardware / toolchains.** Apple Silicon MacBook Pro (arm64), macOS 27.2.1, C+ 0.3.3-alpha
(`~/.capy/work/cplus-sdk/bin/c+`), Python 3.9.6 at `/usr/bin/python3` (Xcode CLT, has Tcl/Tk 8.5),
Python 3.15.3 (Homebrew), Node.js 26.15.1, Swift 6.4.4, Apple clang. All C+ binaries are release
builds produced by the projects' own `build.sh`.

**Timing.** For compute workloads each implementation is run once as warm-up and three times
measured; the reported number is the median CPU time (`user+sys`) per work unit, taken from
`getrusage(RUSAGE_CHILDREN)` deltas around the child process. This avoids scheduler contention on
the loaded shared machine. For latency workloads (cold CLI query, GUI cold start) wall-clock
medians are reported. The raylib-cplus Mandelbrot entry uses each program's own in-process timer
(neither is a process-startup benchmark).

**RSS.** Headless workloads: maximum resident set size from `/usr/bin/time -l` (bytes converted to
KB). GUI apps: `ps -o rss=` after the window has been up and idle for 2.5–5 s (median of 3–5
launches). The red-browser Swift WKWebView baseline adds the RSS of the WebContent XPC helper
processes spawned by that launch (they are not children of the app, so they are matched by
comparing the WebContent PID set before/after the run). Linux/WASM/emulator demos that are not part
of the named workload are not counted.

**Footprints (`baseline_footprint_bytes` / Disk Usage).** Sums measured on this machine with `du`:
- Python stacks (smoo, theos-reader, sewing-pattern): `python3` binary 200,560 B +
  `Python3.framework` 21.2 MB (libpython + stdlib) + `Tcl.framework` 1.6 MB + `Tk.framework` 1.2 MB
  = ~24.8 MB (23.7 MiB).
- Node stacks (all Node game baselines, crow-flock): `node` launcher 33,640 B +
  `libnode.147.dylib` 61.1 MB + the baseline `.mjs` source = ~61.1 MB (58.3 MiB).
- Swift WKWebView (red-browser): Swift binary 61 KB + system `WebKit.framework` 4.2 MB +
  `JavaScriptCore.framework` 0.2 MB (~4.6 MB, system frameworks not bundled by the app).
- Spotlight (macos-launcher): `mdfind` 219 KB + `Spotlight.app` 2.0 MB (~2.3 MB, system).
- C+ side: the statically-linked project binary only (it dynamically links system SDL3 for the
  windowed builds; SDL3 is not included).

**Baselines (all in `benchmarks/compare/baselines/`).**
- `smoo_tk.py` — Tkinter text editor loading the same 150 KB sample file. Tk cannot enter its
  mainloop in this non-interactive shell session, so the baseline constructs and populates the
  window, prints `READY` (startup = spawn → READY) and idles; its edit workload (150 KB insert,
  delete, undo, save) is timed with CPU time. `--selftest` on the C+ side is the closest equivalent
  operation set, not an identical workload.
- `red_browser_wk.swift` — minimal AppKit + WKWebView app (`swiftc -O ... -framework WebKit
  -framework Cocoa`) that loads the same `home.html`; it writes `/tmp/red_browser_wk_ready` once
  its window exists and the page load is issued. Documented roadmap Electron reference
  (2.97 MB download / ~30 MB idle RAM) is cited in the notes as a **reference number, not
  measured**.
- Spotlight — `mdfind` with an equivalent application-name query
  (`kMDItemContentType == 'com.apple.application-bundle' && (kMDItemDisplayName == '*chr*'c ||
  kMDItemFSName == '*chr*'c)`), 7 runs median; the C+ side is `macos-launcher --query chr
  --limit 10`.
- `theos_reader_py.py` — Python mmap/line-index reader with the same 42-row-per-frame layout and
  `--stats` mode (20,000 frames measured, same as C+).
- `sewing_cloth_py.py` — pure-Python port of the 24×16 / 1,418-constraint / 8-iteration Verlet
  solver (500 steps in Python vs 20,000 in C+, both converted to CPU µs per step).
- `game_doom.mjs`, `game_lastdrop.mjs`, `game_formula.mjs`, `game_marrow.mjs`,
  `game_raylib_mandel.mjs` — Node.js 26 ports of each game's 960×600 render kernel (raycast wall
  pass + floor/ceiling for doom/last-drop; top-down track + cars for formula; 480×300 voxel DDA +
  2× upscale for marrow; 320×240 mandelbrot for raylib). The original JS/Web builds were not
  runnable locally, so these kernel ports are the measured baselines, and the C+ figures include
  more work than the kernels (game simulation, sprites, HUD); the notes per row state this and the
  comparison is intentionally conservative. Crow-flock reuses the project's own `baseline.mjs`
  (Node, same spatial-grid algorithm) and `baseline.py` (Python).

**Entries where C+ is slower.** formula-cplus (0.51x vs the Node render kernel), doom-cplus (0.94x
vs the Node raycast kernel), and the GUI-idle RAM comparisons for smoo and the Python-based CLIs
(C+ links SDL3 for its window and uses more idle RSS than pure Tkinter/mdfind). These are reported
as measured rather than smoothed over.

