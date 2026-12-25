# marrow-diorama

A voxel/diorama sandbox in C+: an 8-chunk voxel world (64x32x24) generated from
a seed, meshed chunk-by-chunk into a bump arena, and rendered with a per-pixel
voxel DDA raytracer so block placement and removal show up immediately. The
window and input are SDL3, driven through the Modern C+ `Stage` class.

![marrow-diorama](../../docs/screenshots/marrow-diorama/marrow-diorama.png)

## What it does

- **World**: 64x32x24 voxels split into 8 chunks of 16x16x24. Terrain heights
  come from a layered sine/cosine heightmap plus hashed noise; grass, dirt,
  stone, sand and water layers, a lake below the waterline, and 26 seeded trees
  (wood trunk + leaf canopy).
- **Chunk mesher** (`mesh_chunk`): emits only exposed faces (air neighbour on
  that side) as quads of 4 x 16-byte `MeshVertex` records (position, normal,
  block type) packed by a bump allocator into a per-chunk 512 KiB arena.
  A full 8-chunk rebuild produces 8,928 faces / 35,712 vertices (~572 KiB of
  vertex data) in ~1.4 ms.
- **Renderer**: one ray per pixel through a 480x300 buffer, Amanatides-Woo DDA
  through the voxel grid with bounding-box early-out, face-normal shading,
  per-voxel checker, distance fog and a gradient sky with sun glow; 2x
  upscale to the 960x600 window, HUD with mesh stats and camera state.
- **Editing**: centre-screen crosshair raycast; `Space` places the selected
  block (brick / gold / wood / leaf) on the hit face, `X` removes the hit block;
  the world hash and all chunk meshes update instantly.
- **Modes**: SDL3 window, `--frames N` deterministic headless stats,
  `--selftest`, `--bench N`, `--ppm`.

## Why C+

The diorama runtime is a Modern C+ class (`Diode`) with `init()`, `frame()`,
`scripted_action()` and `drop()`; the chunk mesh store (`MeshArena`) and the
two `Framebuffer`s own their memory and release it in `drop()`; the `Stage`
class (`src/stage.hp`) owns the SDL3 window, renderer, streaming texture and
keyboard state. The mesher stays a tight triple loop over chunk voxels with no
allocation per frame, and C+'s UBSan backstop caught a signed-overflow in the
hash function during development. No AppKit or other platform shim remains.

## Build / run

```sh
./build.sh        # c+ build --release linked with SDL3 (macOS and Linux)
./build.ps1       # Windows build via c+ (set SDL3_DIR to an SDL3 devel tree)
./bin/marrow-diorama                                   # SDL3 window
./bin/marrow-diorama --auto default --seconds 3        # window with scripted edits, auto-exit
./bin/marrow-diorama --frames 90 --ppm out.ppm         # headless stats + frame dump
./bin/marrow-diorama --selftest
./bin/marrow-diorama --bench 300
```

Window/input library: **SDL3** (`sdl3`; `brew install sdl3` on macOS,
`apt-get install libsdl3-dev` on Linux). Headless modes need no display.

## Controls (window)

| Key | Action |
| --- | --- |
| `←` `→` | orbit yaw |
| `↑` `↓` | orbit pitch |
| `Q` / `E` | zoom out / in |
| `W` `A` `S` `D` | move target |
| `Space` | place selected block (or remove if blocked) |
| `X` | remove block under crosshair |
| `1` `2` `3` `4` | select brick / gold / wood / leaf |
| `R` | regenerate world |
| `Esc` | quit |

## Run in the browser (WebAssembly)

The same Modern C+ source builds to WebAssembly: `web/build-wasm.sh` lowers
`src/main.cp` with `c+ --emit-c` and compiles it with
`clang --target=wasm32 -nostdlib` against the freestanding mini-libc in
`web/wasm_shim/` (no emscripten, no wasi-sdk). `wasm/marrow_wasm.cp` is the thin
entry wrapper linked with that lowered source.

Exports: `cp_init()` → pixel count, `cp_reset()`, `cp_frame(dt, held, pressed)`
(advances one tick and renders), `cp_fb()` → RGBA8888 bytes, `cp_w()`,
`cp_h()`, `cp_hash()`. The key bitmask matches `web/wasm_shim/game_keys.h`.

Open `web/index.html` (or run `web/build-wasm.sh` then serve `web/`) to play
it: ←/→ orbit · ↑/↓ pitch · Q/E zoom · W/A/S/D pan · Space place · X remove · 1-4 block · R regenerate.

## Tests

```sh
python3 -m unittest discover -s tests/marrow-diorama -v
```

## Benchmark

| Frames | ms / frame | Frames per second | Chunk mesh (8 chunks) |
| ---: | ---: | ---: | ---: |
| 120 | 32.8 | 30.5 | 1.33 ms / world |
| 300 | 30.4 | 32.9 | 1.35 ms / world |
| 600 | 31.1 | 32.1 | 1.40 ms / world |

Full output and methodology: [benchmarks/marrow-diorama/results.md](../../benchmarks/marrow-diorama/results.md).
