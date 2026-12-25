# pacman benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`c+ build --release`), headless mode `--bench N`: fixed 1/60 s steps of
the deterministic scripted play (press Enter on the attract screen, then hold
left / up / right) with the full 672x864 software renderer — the double-line
maze bitmap blitted 3x, procedural Pac-Man / ghost / fruit sprites, pellets,
HUD and the intro screen — and no window.
Run `python3 benchmarks/pacman/bench.py` to reproduce.

| Frames | ms / frame | Frames per second | Frame hash | Score |
| ---: | ---: | ---: | ---: | ---: |
| 300 | 0.366 | 2731.7 | `7a6210c0` | 10 |
| 900 | 0.177 | 5638.4 | `2498b154` | 230 |
| 1800 | 0.182 | 5502.9 | `719eb04e` | 300 |
| 3600 | 0.175 | 5710.4 | `30642ad3` | 70 |

The 300-frame row pays the one-time wall-mask build (`build_bg()`); after that
a frame is a linear blit of the 224x288 maze mask scaled 3x plus a handful of
sprite loops, so the cost is flat at about 0.18 ms per frame (5 500+ fps, well
above the 60 Hz arcade tick). The WebAssembly build (`web/wasm/pacman.wasm`)
renders the identical framebuffer: the same input script produces the same
FNV-1a frame hash in the browser module as in the native binary
(`tests/pacman/test_pacman.py::test_wasm_module_and_native_parity`).

No external baseline is quoted: floooh/pacman.c is an interactive sokol app
with no headless benchmark mode, so the numbers above are the C+ port's own
measured cost.
