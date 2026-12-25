# raylib-cplus benchmark results

Measured on this Apple Silicon MacBook Pro (macOS 26/27, arm64) with the
release binary (`c+ build --release`), headless mode (no window, no GPU).
Run `python3 benchmarks/raylib-cplus/bench.py` to reproduce.

| Workload | Measurement |
| --- | --- |
| Intel 8080 emulator — 200 VRAM frames, 12,903,000 instructions | 154.0 ms total -> **83.8M instructions/s** |
| Step sequencer — 16 bars (1,411,072 samples = 64 s @ 44.1 kHz) | 46.2 ms -> **692x realtime** |
| Mandelbrot — 320x240, max_iter 128 (76,800 px) | 3.99 ms -> **19.2M px/s** |

Notes:
- The emulator number includes the host-side VRAM bit-blit (224x256 px per frame), not just CPU steps.
- The sequencer synthesizes every voice from scratch (square/triangle/sine/noise) and clamps to int16; output peak 26,884 of 32,767, RMS ~3.2k.
- The raylib GUI itself is VSync'd at 60 FPS (`SetTargetFPS(60)`) and is not part of these numbers.
