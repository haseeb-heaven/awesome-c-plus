# pomodoro benchmark results

Measured on this Apple Silicon MacBook Pro (macOS, arm64) with the release
binary (`build.sh`, Modern C+ 0.4.0-alpha, SDL3). `--bench N` renders N full
frames — mode tabs, header, anti-aliased progress ring (two 64+ segment quads
with round joins), digits, controls — with the SDL dummy video driver and
vsync disabled. Run `python3 benchmarks/pomodoro/bench.py` to reproduce.

| Frames | Total | ms / frame | Frames per second |
| ---: | ---: | ---: | ---: |
| 120 | 65.3 ms | 0.544 ms | 1837 |
| 300 | 201.7 ms | 0.672 ms | 1488 |
| 600 | 362.9 ms | 0.605 ms | 1653 |

The 420×520 frame costs about 0.6 ms of CPU; the chime is synthesized once
(24,000 float samples, 48 kHz) and pushed to an SDL3 audio stream only when a
session finishes in a real window.

No external baseline is quoted: the Goose original needs the Goose toolchain
and a prebuilt binary is not published in the source repository, so the
numbers above are the project's own measured cost.
