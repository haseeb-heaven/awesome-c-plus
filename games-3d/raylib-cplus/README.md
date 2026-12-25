# raylib-cplus

Thin, zero-cost C+ bindings over raylib's C ABI — plus three demos that share
one binary: an Intel 8080 emulator, an 8-track step sequencer, and a
Mandelbrot renderer.

![raylib-cplus demos](../../docs/screenshots/raylib-cplus/raylib-cplus-demos.png)

## The bindings (`src/raylib_cplus.hp`)

The header is a set of Modern C+ classes that wrap one raylib handle each and
lower to direct raylib calls (no allocation, no indirection, same ABI). The
constructor acquires the resource and `drop()` releases it; C+ runs `drop()`
automatically when the value leaves scope, so every exit path — early return,
error, or normal end of scope — cleans up exactly once:

```c
RlWindow win = RlWindow(960, 600, "title");     // InitWindow / CloseWindow
RlAudio audio = RlAudio();                      // InitAudioDevice / CloseAudioDevice
RlTexture tex = RlTexture(image);               // LoadTextureFromImage / UnloadTexture
RlRenderTarget rt = RlRenderTarget(320, 240);   // LoadRenderTexture / UnloadRenderTexture
RlModel model = RlModel(mesh);                  // LoadModelFromMesh / UnloadModel
RlSound sound = RlSound("clip.wav");            // LoadSound / UnloadSound
```

Small value helpers (`rl_rgb`, `rl_rgba`, `rl_mix`, `rl_rect`, `rl_vec2`) keep
call sites free of compound-literal noise. Panel pixel buffers are owned by
`PixBuf` / `RgbaBuf` classes with `drop()`; the window plays the sequencer bar
through raylib audio (`RlSound::play()`). C+ nullability annotations
(`CPLUS_NULLABLE`) mark the optional CLI outputs.

raylib 6.2 is vendored for macOS arm64 in `vendor/raylib/` (`raylib.h` +
`libraylib.a`, zlib licensed). On Linux `build.sh` links the system raylib via
`pkg-config` instead.

## The demos

All three demos render real data and are asserted by the tests:
headless mode never opens a window — it writes a PPM/WAV artefact and prints a
one-line JSON summary.

### 1. Intel 8080 emulator (`--demo 8080`)

`src/loader8080.h` interprets the documented 8080 opcode set (moves, 8/16-bit
ALU, DAA, rotates, conditional/unconditional jumps and calls, returns, stack,
XCHG/XTHL/PCHL/SPHL, IN/OUT, HLT; cycle counts per instruction). Four
hand-assembled ROMs are embedded:

| ROM | What it proves | Result |
| --- | --- | --- |
| `ROM_SUM` | `LXI/MVI/ADD/INX/MOV M/DCR/JNZ/STA/OUT/HLT`, sum 1..10 | `A = 55`, `mem[0x2001] = 55`, port 1 = 55 |
| `ROM_CALL` | `CALL/RET` + `DCR/JNZ` loop | `A = 15` |
| `ROM_STACK` | `PUSH/POP/DAD/XCHG` | `HL = 0x1234`, `DE = 0x5678` |
| `ROM_DAA` | BCD add `0x15 + 0x27` | `A = 0x42` |
| `ROM_PLASMA` | 7168 bytes of 1bpp VRAM at `0x2400`, animated by register `D` | full 224x256 frame |

Headless mode runs the plasma ROM for N frames and dumps the 224x256 VRAM
image (`--out file.ppm`); the GUI panel shows the same VRAM live.

### 2. Step sequencer (`--demo seq`)

`src/sequencer.h` — 8 tracks x 16 steps, voices synthesized from scratch at
44.1 kHz: 25% square lead, triangle bass, sine arpeggio, slow sine pad, pitch
swept-sine kick, noise+body snare, high-passed noise hat, sine blip. Noise is
xorshift-seeded per bar so renders are byte-identical. Headless mode writes a
16-bit mono WAV (`--out file.wav`, default 4 bars = 8 s).

### 3. Mandelbrot (`--demo mandel`)

`src/mandelbrot.h` — smooth 256-entry palette, configurable zoom/iterations.
Headless mode dumps a 320x240 P6 PPM (`--out file.ppm`, `--zoom`, `--iter`).

## Build

```sh
./build.sh          # macOS: vendored raylib.a + frameworks; Linux: pkg-config raylib
./build.ps1         # Windows: set RAYLIB_DIR to a Windows raylib install (documented)
```

## Run

```sh
./bin/raylib-cplus                                  # raylib window, all three panels
./bin/raylib-cplus --demo all --frames 300          # window, auto-exit after 300 frames
./bin/raylib-cplus --selftest                       # emulator + sequencer + mandelbrot assertions
./bin/raylib-cplus --demo 8080 --headless --frames 48 --out vram.ppm
./bin/raylib-cplus --demo seq --headless --bars 4 --out seq.wav
./bin/raylib-cplus --demo mandel --headless --iter 128 --out mandel.ppm
```

## Controls (window)

The combined view is a live dashboard that also plays the sequencer bar as a
loop; close the window or press `Esc` to quit. `--demo 8080|seq|mandel` shows a
single panel.

## Tests

```sh
python3 -m unittest discover -s tests/raylib-cplus -v
```

## Benchmark

Measured with `python3 benchmarks/raylib-cplus/bench.py` on this Apple Silicon
MacBook Pro, release build:

| Workload | Result |
| --- | --- |
| 8080 emulator (200 VRAM frames, 12.9M instructions) | 83.8M instructions/s (154 ms) |
| Step sequencer (16 bars = 64 s of audio) | 46.2 ms -> 692x realtime |
| Mandelbrot 320x240 @ 128 iter | 3.99 ms -> 19.2M px/s |

Full output and methodology: [benchmarks/raylib-cplus/results.md](../../benchmarks/raylib-cplus/results.md).
