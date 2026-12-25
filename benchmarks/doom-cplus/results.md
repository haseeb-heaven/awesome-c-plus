# doom-cplus benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`c+ build --release`, `games/doom-cplus/bin/doom-cplus`, 168,856 bytes
= 164.9 KiB) against the shareware `doom1.wad` v1.9
(MD5 `f0cefca49926d00903cf57551d901abe`).
Run `python3 benchmarks/doom-cplus/bench.py` to reproduce.

## Engine throughput (deterministic proof/autoplay, headless)

The engine ticks at a fixed 35 Hz in the window; the proof path runs the same
`doom_tick()` loop as fast as it can, with the bot input, full 320×200 BSP
render and the 35 Hz FM-synth audio pass per tic.

| Map | Tics | Wall time | Tics / second | Speed-up vs 35 Hz | Audio peak |
| ---: | ---: | ---: | ---: | ---: | ---: |
| E1M1 | 300 | 168.7 ms | 1778 | 51× | 0.64 |
| E1M1 | 1000 | 820.5 ms | 1219 | 35× | 1.00 |
| E1M1 | 1000 | 823.4 ms | 1214 | 35× | 1.00 |
| E1M5 | 300 | 302.6 ms | 991 | 28× | 0.40 |
| E1M8 | 300 | 153.3 ms | 1957 | 56× | 0.40 |

E1M1 with the bot fighting, opening the first door and taking fire settles
around **1.2k tics/s** (≈ 0.82 ms per tic, ~35× realtime), so the 35 Hz game
loop has ample headroom on this machine.

## Memory

| Measurement | Value |
| --- | ---: |
| Peak RSS, proof run (1000 tics, E1M1) | 23,168 KiB (22.6 MiB) |
| Peak RSS, SDL3 host (`--frames 70`, SDL dummy video/audio) | 33,536 KiB (32.8 MiB) |
| Release binary size | 168,856 bytes (164.9 KiB) |
| Dynamically linked libraries | SDL3, libSystem (libm folded in) |

Most of the proof-run RSS is the engine's static 8 MiB WAD buffer plus the
engine state; the SDL host adds ~10 MiB for SDL3, the window, renderer and
audio stream.

## Notes

- The windowed host paces to 35 Hz with `SDL_DelayNS`, so it locks to the
  game's original tic rate; the numbers above measure the engine, not the
  pacer.
- The release build uses `--release --default --no-werror --sanitize=none`,
  the same flags as the other GPU/game projects in this repository.
