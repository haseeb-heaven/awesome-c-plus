// Node.js (V8) baseline for raylib-cplus: Mandelbrot kernel (320x240, 128
// iterations) ported from the C+ mandelbrot demo. Emulator/sequencer demos
// are not ported. Usage: node game_raylib_mandel.mjs [iters]

const W = 320, H = 240, MAX_ITER = 128;
const buf = new Uint32Array(W * H);

function render() {
  for (let y = 0; y < H; y++) {
    const ci = (y / H) * 2.6 - 1.3;
    for (let x = 0; x < W; x++) {
      const cr = (x / W) * 3.4 - 2.2;
      let zr = 0, zi = 0, it = 0;
      while (it < MAX_ITER) {
        const zr2 = zr * zr, zi2 = zi * zi;
        if (zr2 + zi2 > 4.0) break;
        const nzr = zr2 - zi2 + cr;
        zi = 2.0 * zr * zi + ci;
        zr = nzr;
        it++;
      }
      const v = it === MAX_ITER ? 0 : (it * 255 / MAX_ITER) | 0;
      buf[y * W + x] = (v << 16) | ((v * 3 / 4) << 8) | (255 - v);
    }
  }
}

function hashPixels() {
  let h = 2166136261;
  for (let i = 0; i < buf.length; i++) { h ^= buf[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

const reps = Number(process.argv[2] || 10);
render();
const t0 = process.hrtime.bigint();
for (let i = 0; i < reps; i++) render();
const dt = Number(process.hrtime.bigint() - t0) / 1e9;
const px = W * H;
console.log(JSON.stringify({
  impl: "node-baseline", workload: "raylib-cplus mandelbrot 320x240 max_iter 128 (emulator/sequencer not ported)",
  reps, pixels: px, pixels_total: px * reps, seconds: +dt.toFixed(4),
  ms_per_rep: +(dt * 1000.0 / reps).toFixed(3),
  px_per_sec: +(px * reps / dt).toFixed(0), hash: hashPixels().toString(16)
}));
