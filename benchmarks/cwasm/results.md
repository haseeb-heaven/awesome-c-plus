# cwasm benchmarks

Measured on this machine (arm64, macOS-27.2.1-arm64-arm-64bit-Mach-O) with `python3 benchmarks/cwasm/bench.py --runs 7`. Times are wall time; nothing here is estimated.

- Binary: `apps/cwasm/bin/cwasm` — 202,104 bytes (release, C+ v0.3.3-alpha)
- Corpus: 13 real `.wasm` files from `web/wasm/` (948,446 bytes) plus a generated `synthetic-big.wasm` (82,843 bytes, 1,200 functions).
- In-process validation: `cwasm validate FILE --repeat N` divides out process start-up; Node runs `WebAssembly.validate` N times in one process. Ratio = node / cwasm (>1 means C+ faster).

| Module | Bytes | cwasm ms | Node ms | Ratio | cwasm MB/s | Node MB/s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `cpip.wasm` | 68,600 | 0.742 | 0.223 | 0.30x | 92 | 308 |
| `cplusdb.wasm` | 77,956 | 0.712 | 0.227 | 0.32x | 110 | 343 |
| `cpython.wasm` | 92,173 | 0.615 | 0.185 | 0.30x | 150 | 498 |
| `doom.wasm` | 68,318 | 0.551 | 0.202 | 0.37x | 124 | 339 |
| `formula.wasm` | 221,760 | 1.986 | 0.404 | 0.20x | 112 | 548 |
| `last-drop.wasm` | 92,586 | 0.666 | 0.278 | 0.42x | 139 | 333 |
| `maze-3d.wasm` | 25,921 | 0.270 | 0.103 | 0.38x | 96 | 251 |
| `mu.wasm` | 59,834 | 0.438 | 0.246 | 0.56x | 137 | 243 |
| `pacman.wasm` | 53,405 | 0.420 | 0.187 | 0.44x | 127 | 286 |
| `retro-maze-3d.wasm` | 29,576 | 0.344 | 0.105 | 0.31x | 86 | 282 |
| `snake.wasm` | 24,720 | 0.254 | 0.085 | 0.34x | 97 | 289 |
| `tic-tac-toe.wasm` | 40,853 | 0.332 | 0.465 | 1.40x | 123 | 88 |
| `uq.wasm` | 92,744 | 0.650 | 0.252 | 0.39x | 143 | 369 |
| `synthetic-big.wasm` | 82,843 | 1.506 | 0.233 | 0.15x | 55 | 356 |
| **total / aggregate** | 1,031,289 | 9.486 | 3.196 | 0.34x | 109 | 323 |

Verdict: C+ is faster on 1 of 14 modules; Node is faster on 13 (aggregate ratio 0.34x means cwasm is slower than Node).

## End-to-end CLI process time (formula.wasm, 221,760 bytes)

| Command | Median ms | Min–Max ms |
| --- | ---: | ---: |
| `cwasm validate` | 8.55 | 7.55–14.60 |
| `cwasm inspect` | 6.64 | 5.06–12.82 |
| `cwasm sections` | 7.06 | 5.38–9.83 |
| `cwasm disassemble` | 37.29 | 34.40–56.51 |
| `cwasm stats` | 11.24 | 10.19–13.01 |
| `cwasm names` | 3.85 | 3.21–5.45 |
| `cwasm exports` | 4.55 | 3.45–7.86 |

## Recode (canonical re-encoding)

- `formula.wasm`: 221,760 -> 213,790 bytes (3.6% smaller) in 6.90 ms; the C+ wasm emitter pads LEB128 immediates to fixed width and recode shrinks them to minimal form.

## Notes

- Node.js `WebAssembly.validate` performs the same decode + validate pass with a heavily optimised C++ engine (V8 validator) and is the baseline.
- `cwasm validate` uses `--repeat` to measure decoder + validator work without process start-up (~8 ms on this Mac).
- Peak RSS was not measured for this run; all modules in the corpus are under 250 KB.
