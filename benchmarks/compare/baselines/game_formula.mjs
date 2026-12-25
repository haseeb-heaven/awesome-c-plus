// Node.js (V8) baseline for formula-cplus: port of the 960x600 top-down render
// (grass clear, 135 track quads, kerbs, centreline, 20 cars) from
// games-3d/formula-cplus/src/main.cp. The 20-car physics step and HUD/minimap
// are not ported; cars sit on the starting grid as in Race::init.
// Usage: node game_formula.mjs [frames]

const W = 960, H = 600, MAX_CARS = 20, PI = Math.PI;
const DS = 1.0;
const SEGS = [[240, 0.000, 15], [90, 0.012, 14], [70, 0.020, 13], [200, 0.000, 15], [90, 0.016, 13],
  [60, -0.018, 12], [50, 0.022, 12], [210, 0.000, 15], [80, 0.018, 13], [90, 0.010, 14]];
const CAR_COLORS = [0xE63946, 0x457B9D, 0x2A9D8F, 0xE9C46A, 0xF4A261, 0x9B5DE5, 0xF15BB5, 0x00BBF9,
  0x00F5D4, 0xFEE440, 0xFF6B6B, 0x4ECDC4, 0xFFE66D, 0x95E1D3, 0xF38181, 0xAA96DA,
  0xFCBAD3, 0xFFFFD2, 0xA8DADC, 0xFFB703];

function rgb(r, g, b) {
  r = r < 0 ? 0 : r > 255 ? 255 : r;
  g = g < 0 ? 0 : g > 255 ? 255 : g;
  b = b < 0 ? 0 : b > 255 ? 255 : b;
  return (r << 16) | (g << 8) | b;
}
function shade(c, k) { return rgb(((c >> 16) & 255) * k, ((c >> 8) & 255) * k, (c & 255) * k); }

function buildTrack() {
  let a = 0;
  for (const s of SEGS) a += s[1] * s[0];
  const target = a >= 0 ? 2 * PI : -2 * PI;
  const factor = Math.abs(a) > 1e-4 ? target / a : 1.0;
  const px = [], py = [], ang = [], width = [];
  let x = 0, y = 0, angv = 0;
  for (const s of SEGS) {
    const steps = s[0] | 0, k = s[1] * factor;
    for (let i = 0; i < steps; i++) {
      px.push(x); py.push(y); ang.push(angv); width.push(s[2]);
      x += Math.cos(angv) * DS; y += Math.sin(angv) * DS; angv += k * DS;
    }
  }
  const n = px.length;
  const dx = px[n - 1] + Math.cos(ang[n - 1]) * DS - px[0];
  const dy = py[n - 1] + Math.sin(ang[n - 1]) * DS - py[0];
  for (let i = 0; i < n; i++) { const f = i / n; px[i] -= dx * f; py[i] -= dy * f; }
  return { n, px, py, ang, width, len: n * DS };
}

function wrapIdx(t, prog) {
  let i = Math.floor(prog / DS) % t.n;
  if (i < 0) i += t.n;
  return i;
}
function mod(i, n) { return ((i % n) + n) % n; }
function trackEdge(t, i, off) {
  const k = mod(i, t.n);
  const a = t.ang[k];
  return [t.px[k] + (-Math.sin(a)) * off, t.py[k] + Math.cos(a) * off];
}
function project(wx, wy, camx, camy, ca, sa, scale) {
  const dx = wx - camx, dy = wy - camy;
  const fwd = dx * ca + dy * sa;
  const right = -dx * sa + dy * ca;
  return [W * 0.5 + right * scale, H * 0.70 - fwd * scale];
}

const fb = new Uint32Array(W * H);
function pxSet(x, y, c) { if (x >= 0 && y >= 0 && x < W && y < H) fb[y * W + x] = c; }
function tri(ax, ay, bx, by, cx, cy, c) {
  const minx = Math.floor(Math.min(ax, bx, cx)) - 1, maxx = Math.ceil(Math.max(ax, bx, cx)) + 1;
  const miny = Math.floor(Math.min(ay, by, cy)) - 1, maxy = Math.ceil(Math.max(ay, by, cy)) + 1;
  const d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
  if (Math.abs(d) < 1e-6) return;
  for (let y = miny; y <= maxy; y++) for (let x = minx; x <= maxx; x++) {
    const pxx = x + 0.5, pyy = y + 0.5;
    const w0 = ((by - cy) * (pxx - cx) + (cx - bx) * (pyy - cy)) / d;
    const w1 = ((cy - ay) * (pxx - cx) + (ax - cx) * (pyy - cy)) / d;
    const w2 = 1.0 - w0 - w1;
    if (w0 >= 0 && w1 >= 0 && w2 >= 0) pxSet(x, y, c);
  }
}
function line(x0, y0, x1, y1, c) {
  let dx = x1 - x0, dy = y1 - y0;
  if (dx < 0) dx = -dx; if (dy < 0) dy = -dy;
  const sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
  let err = dx - dy;
  for (let guard = 0; guard < 8192; guard++) {
    pxSet(x0, y0, c);
    if (x0 === x1 && y0 === y1) break;
    const e2 = 2 * err;
    if (e2 > -dy) { err -= dy; x0 += sx; }
    if (e2 < dx) { err += dx; y0 += sy; }
  }
}
function circle(cx, cy, r, c) {
  for (let y = -r; y <= r; y++) for (let x = -r; x <= r; x++)
    if (x * x + y * y <= r * r) pxSet(cx + x, cy + y, c);
}

const track = buildTrack();
const cars = [];
for (let i = 0; i < MAX_CARS; i++) {
  let prog = track.len - 2.0 - Math.floor(i / 2) * 3.6 - (i % 2) * 1.8;
  if (prog < 0) prog += track.len;
  const k = wrapIdx(track, prog);
  cars.push({ x: track.px[k], y: track.py[k], ang: track.ang[k], prog, color: CAR_COLORS[i] });
}

function render() {
  for (let gy = 0; gy < H; gy++) {
    const c1 = 22 + (gy / 14 | 0), c2 = 42 + (gy / 9 | 0);
    const c = rgb(c1, c2 + 14, c1 + 8);
    fb.fill(c, gy * W, gy * W + W);
  }
  const cam = cars[0];
  const ci = wrapIdx(track, cam.prog);
  const camx = cam.x, camy = cam.y, ca = Math.cos(cam.ang), sa = Math.sin(cam.ang);
  const scale = 6.2;
  for (let k = 120; k >= -14; k--) {
    const i0 = ci + k, i1 = ci + k + 1;
    const hw0 = track.width[mod(i0, track.n)] * 0.5, hw1 = track.width[mod(i1, track.n)] * 0.5;
    const [lx0, ly0] = trackEdge(track, i0, hw0), [rx0, ry0] = trackEdge(track, i0, -hw0);
    const [lx1, ly1] = trackEdge(track, i1, hw1), [rx1, ry1] = trackEdge(track, i1, -hw1);
    const [a0, b0] = project(lx0, ly0, camx, camy, ca, sa, scale);
    const [a1, b1] = project(rx0, ry0, camx, camy, ca, sa, scale);
    const [a2, b2] = project(lx1, ly1, camx, camy, ca, sa, scale);
    const [a3, b3] = project(rx1, ry1, camx, camy, ca, sa, scale);
    const asphalt = ((k + 14) % 2 === 0) ? rgb(52, 54, 62) : rgb(48, 50, 58);
    tri(a0, b0, a1, b1, a2, b2, asphalt);
    tri(a1, b1, a3, b3, a2, b2, asphalt);
  }
  for (let k = 120; k >= -14; k--) {
    const i0 = ci + k, i1 = ci + k + 1;
    const ki = mod(i0, track.n);
    const kerb = (Math.floor(ki / 4) % 2 === 0) ? rgb(210, 50, 50) : rgb(235, 235, 235);
    const hw0 = track.width[ki] * 0.5, hw1 = track.width[mod(i1, track.n)] * 0.5;
    for (const side of [1, -1]) {
      const [lx0, ly0] = trackEdge(track, i0, side * hw0);
      const [l2x0, l2y0] = trackEdge(track, i0, side * (hw0 + 1.4));
      const [lx1, ly1] = trackEdge(track, i1, side * hw1);
      const [l2x1, l2y1] = trackEdge(track, i1, side * (hw1 + 1.4));
      const [a0, b0] = project(lx0, ly0, camx, camy, ca, sa, scale);
      const [a1, b1] = project(l2x0, l2y0, camx, camy, ca, sa, scale);
      const [a2, b2] = project(lx1, ly1, camx, camy, ca, sa, scale);
      const [a3, b3] = project(l2x1, l2y1, camx, camy, ca, sa, scale);
      tri(a0, b0, a1, b1, a2, b2, kerb);
      tri(a1, b1, a3, b3, a2, b2, kerb);
    }
    if (Math.floor(ki / 6) % 2 === 0) {
      const k1 = mod(i1, track.n);
      const [cx0, cy0] = project(track.px[ki], track.py[ki], camx, camy, ca, sa, scale);
      const [cx1, cy1] = project(track.px[k1], track.py[k1], camx, camy, ca, sa, scale);
      line(cx0 | 0, cy0 | 0, cx1 | 0, cy1 | 0, rgb(200, 200, 210));
    }
  }
  const order = [];
  const dist = new Float64Array(MAX_CARS);
  for (let i = 0; i < MAX_CARS; i++) {
    order.push(i);
    dist[i] = (cars[i].x - camx) ** 2 + (cars[i].y - camy) ** 2;
  }
  for (let i = 0; i < MAX_CARS; i++) for (let j = i + 1; j < MAX_CARS; j++)
    if (dist[order[j]] > dist[order[i]]) { const t = order[i]; order[i] = order[j]; order[j] = t; }
  for (let oi = 0; oi < MAX_CARS; oi++) {
    const i = order[oi];
    const [sx, sy] = project(cars[i].x, cars[i].y, camx, camy, ca, sa, scale);
    const [tx, ty] = project(cars[i].x + Math.cos(cars[i].ang) * 1.6, cars[i].y + Math.sin(cars[i].ang) * 1.6, camx, camy, ca, sa, scale);
    let fx = tx - sx, fy = ty - sy;
    let fl = Math.sqrt(fx * fx + fy * fy); if (fl < 0.01) fl = 0.01;
    fx /= fl; fy /= fl;
    const pxn = -fy, pyn = fx;
    let rad = 6.5 / (1.0 + Math.sqrt(dist[i]) * 0.004); if (rad < 2.2) rad = 2.2;
    const nose_x = sx + fx * rad * 1.5, nose_y = sy + fy * rad * 1.5;
    const tail_x = sx - fx * rad * 1.1, tail_y = sy - fy * rad * 1.1;
    const l_x = sx + pxn * rad * 0.75, l_y = sy + pyn * rad * 0.75;
    const r_x = sx - pxn * rad * 0.75, r_y = sy - pyn * rad * 0.75;
    tri(nose_x, nose_y, l_x, l_y, r_x, r_y, cars[i].color);
    tri(tail_x, tail_y, l_x, l_y, r_x, r_y, shade(cars[i].color, 0.7));
    circle((sx + fx * rad * 0.15) | 0, (sy + fy * rad * 0.15) | 0, (rad * 0.28 | 0) + 1, rgb(20, 24, 32));
    if (i === 0) {
      circle((sx + pxn * 0.1) | 0, (sy + pyn * 0.1) | 0, (rad | 0) + 2, rgb(255, 255, 255));
      tri(nose_x, nose_y, l_x, l_y, r_x, r_y, cars[i].color);
      circle((sx + fx * rad * 0.15) | 0, (sy + fy * rad * 0.15) | 0, (rad * 0.28 | 0) + 1, rgb(20, 24, 32));
    }
  }
}

function hashPixels() {
  let h = 2166136261;
  for (let i = 0; i < fb.length; i += 13) { h ^= fb[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

const frames = Number(process.argv[2] || 300);
render();
const t0 = process.hrtime.bigint();
for (let i = 0; i < frames; i++) render();
const dt = Number(process.hrtime.bigint() - t0) / 1e9;
console.log(JSON.stringify({
  impl: "node-baseline", workload: "formula-cplus top-down track+cars render 960x600 (20-car physics + HUD/minimap omitted)",
  frames, seconds: +dt.toFixed(4), ms_per_frame: +(dt * 1000.0 / frames).toFixed(3),
  fps: +(frames / dt).toFixed(1), hash: hashPixels().toString(16).padStart(8, "0")
}));
