#!/usr/bin/env node
// Node.js (V8) boids + spatial hash baseline, same algorithm as flock_core.h.
// Usage: node baseline.mjs [boids] [frames]
const N = parseInt(process.argv[2] || "2048", 10);
const FRAMES = parseInt(process.argv[3] || "120", 10);
const W = 1280.0, H = 800.0, CELL = 32.0, GW = 40, GH = 25, NCELLS = GW * GH;
const PERCEPT = 28.0, SEP = 10.0, PERCEPT2 = PERCEPT * PERCEPT, SEP2 = SEP * SEP;

let rng = 0xC0FFEE11;
function rnd() {
  let x = rng;
  x ^= (x << 13) >>> 0; x ^= x >>> 17; x ^= (x << 5) >>> 0;
  rng = x >>> 0;
  return rng;
}
const px = new Float32Array(N), py = new Float32Array(N), vx = new Float32Array(N), vy = new Float32Array(N);
for (let i = 0; i < N; i++) {
  px[i] = ((rnd() & 0xFFFF) / 65536) * W;
  py[i] = ((rnd() & 0xFFFF) / 65536) * H;
  const a = ((rnd() & 0xFFFF) / 65536) * 2 * Math.PI;
  const sp = 35 + ((rnd() & 0xFFFF) / 65536) * 30;
  vx[i] = Math.cos(a) * sp; vy[i] = Math.sin(a) * sp;
}
const count = new Int32Array(NCELLS), start = new Int32Array(NCELLS + 1);
const cursor = new Int32Array(NCELLS), items = new Int32Array(N);
const ax = new Float32Array(N), ay = new Float32Array(N);

const t0 = process.hrtime.bigint();
for (let f = 0; f < FRAMES; f++) {
  count.fill(0);
  for (let i = 0; i < N; i++) {
    let cx = (px[i] / CELL) | 0, cy = (py[i] / CELL) | 0;
    if (cx >= GW) cx = GW - 1; if (cy >= GH) cy = GH - 1;
    count[cy * GW + cx]++;
  }
  let acc = 0;
  for (let c = 0; c < NCELLS; c++) { start[c] = acc; cursor[c] = acc; acc += count[c]; }
  start[NCELLS] = acc;
  for (let i = 0; i < N; i++) {
    let cx = (px[i] / CELL) | 0, cy = (py[i] / CELL) | 0;
    if (cx >= GW) cx = GW - 1; if (cy >= GH) cy = GH - 1;
    items[cursor[cy * GW + cx]++] = i;
  }
  for (let i = 0; i < N; i++) {
    const kx = px[i], ky = py[i], kvx = vx[i], kvy = vy[i];
    let cx = (kx / CELL) | 0, cy = (ky / CELL) | 0;
    if (cx >= GW) cx = GW - 1; if (cy >= GH) cy = GH - 1;
    let sx = 0, sy = 0, alx = 0, aly = 0, cohx = 0, cohy = 0, nb = 0;
    for (let oy = -1; oy <= 1; oy++) {
      let gy = cy + oy; if (gy < 0) gy += GH; else if (gy >= GH) gy -= GH;
      for (let ox = -1; ox <= 1; ox++) {
        let gx = cx + ox; if (gx < 0) gx += GW; else if (gx >= GW) gx -= GW;
        const c = gy * GW + gx;
        for (let s = start[c]; s < start[c + 1]; s++) {
          const j = items[s];
          if (j === i) continue;
          let dx = px[j] - kx, dy = py[j] - ky;
          if (dx > W * 0.5) dx -= W; else if (dx < -W * 0.5) dx += W;
          if (dy > H * 0.5) dy -= H; else if (dy < -H * 0.5) dy += H;
          const d2 = dx * dx + dy * dy;
          if (d2 > PERCEPT2 || d2 < 1e-6) continue;
          nb++;
          alx += vx[j]; aly += vy[j];
          cohx += dx; cohy += dy;
          if (d2 < SEP2) { const inv = 1.0 / d2; sx -= dx * inv; sy -= dy * inv; }
        }
      }
    }
    if (nb > 0) {
      const invn = 1.0 / nb;
      ax[i] = sx * 24.0 + (alx * invn - kvx) * 1.35 + cohx * invn * 0.55;
      ay[i] = sy * 24.0 + (aly * invn - kvy) * 1.35 + cohy * invn * 0.55;
    } else { ax[i] = 0; ay[i] = 0; }
  }
  const dt = 1 / 60;
  for (let i = 0; i < N; i++) {
    let x = vx[i] + ax[i] * dt, y = vy[i] + ay[i] * dt;
    let sp = Math.sqrt(x * x + y * y);
    if (sp > 92) { x = x / sp * 92; y = y / sp * 92; }
    else if (sp < 34) { x = x / sp * 34; y = y / sp * 34; }
    vx[i] = x; vy[i] = y;
    let nx = px[i] + x * dt, ny = py[i] + y * dt;
    if (nx < 0) nx += W; else if (nx >= W) nx -= W;
    if (ny < 0) ny += H; else if (ny >= H) ny -= H;
    px[i] = nx; py[i] = ny;
  }
}
const seconds = Number(process.hrtime.bigint() - t0) / 1e9;
console.log(JSON.stringify({ impl: "node", boids: N, frames: FRAMES, seconds,
  steps_per_sec: FRAMES / seconds, boid_steps_per_sec: FRAMES * N / seconds }));
