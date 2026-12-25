/*
 * wasm_check.mjs — drive the browser build (web/wasm/pacman.wasm) under Node
 * with the same input script as the native headless binary and print the
 * resulting state as JSON:
 *
 *   node tests/pacman/wasm_check.mjs web/wasm/pacman.wasm 400 [out.ppm]
 *
 * frame 0 presses Enter (leave the attract screen), frames 1..N-1 hold
 * ArrowLeft. The frame hash is the same FNV-1a over the RGBA pixels that the
 * native binary prints in --shot, so native and WebAssembly must agree.
 */
import fs from 'node:fs';

const wasmPath = process.argv[2] || 'web/wasm/pacman.wasm';
const frames = parseInt(process.argv[3] || '400', 10);
const outPath = process.argv[4] || '';

const ENTER = 1 << 23;
const LEFT = 1 << 2;

const bytes = fs.readFileSync(wasmPath);
const mod = await WebAssembly.instantiate(bytes, { env: { now_ms: () => Date.now() } });
const e = mod.instance.exports;
const n = e.cp_init();
const W = e.cp_w(), H = e.cp_h();
let sounds = 0;
for (let i = 0; i < frames; i++) {
  if (i === 0) e.cp_frame(1 / 60, 0, ENTER);
  else e.cp_frame(1 / 60, LEFT, 0);
  if (e.cp_sound()) sounds++;
}
const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), W * H * 4);
let h = 2166136261 >>> 0;
for (let i = 0; i < W * H; i++) {
  const px = ((fb[i * 4] << 16) | (fb[i * 4 + 1] << 8) | fb[i * 4 + 2]) >>> 0;
  h ^= px;
  h = Math.imul(h, 16777619) >>> 0;
}
const colors = new Set();
for (let i = 0; i < fb.length; i += 4 * 53) colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
if (outPath) {
  const out = Buffer.alloc(W * H * 3);
  for (let i = 0; i < W * H; i++) {
    out[i * 3] = fb[i * 4]; out[i * 3 + 1] = fb[i * 4 + 1]; out[i * 3 + 2] = fb[i * 4 + 2];
  }
  fs.writeFileSync(outPath, Buffer.concat([Buffer.from(`P6\n${W} ${H}\n255\n`), out]));
}
console.log(JSON.stringify({
  init: n, w: W, h: H, frames, state: e.cp_state(), score: e.cp_score(),
  hash: ('00000000' + (h >>> 0).toString(16)).slice(-8), colors: colors.size, sounds
}));
