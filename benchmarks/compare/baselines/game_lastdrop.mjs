// Node.js (V8) baseline for last-drop: port of the 960x600 raycast wall +
// floor grid pass from games-3d/last-drop/src/main.cp. Boss/bullet/particle
// simulation and sprites are not ported; the camera rotates across frames.
// Usage: node game_lastdrop.mjs [frames]

const W = 960, H = 600, FOV_TAN = 0.72;
const MAPW = 32, MAPH = 32;

function rgb(r, g, b) {
  r = r < 0 ? 0 : r > 255 ? 255 : r;
  g = g < 0 ? 0 : g > 255 ? 255 : g;
  b = b < 0 ? 0 : b > 255 ? 255 : b;
  return (r << 16) | (g << 8) | b;
}
function shade(c, k) {
  return rgb(((c >> 16) & 255) * k, ((c >> 8) & 255) * k, (c & 255) * k);
}
function mixc(a, b, t) {
  if (t < 0) t = 0; if (t > 1) t = 1;
  const ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
  const br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
  return rgb(ar + (br - ar) * t, ag + (bg - ag) * t, ab + (bb - ab) * t);
}

const arena = new Uint8Array(MAPW * MAPH);
function genArena(seed) {
  let rng = seed >>> 0;
  const rnd = () => { rng ^= rng << 13; rng >>>= 0; rng ^= rng >>> 17; rng ^= rng << 5; rng >>>= 0; return rng; };
  for (let y = 0; y < MAPH; y++) for (let x = 0; x < MAPW; x++)
    arena[y * MAPW + x] = (x === 0 || y === 0 || x === MAPW - 1 || y === MAPH - 1) ? 1 : 0;
  for (let k = 0; k < 8; k++) {
    const a = k * Math.PI / 4.0;
    const cx = (16.5 + Math.cos(a) * 9.5) | 0, cy = (16.5 + Math.sin(a) * 9.5) | 0;
    arena[cy * MAPW + cx] = 2;
    arena[cy * MAPW + cx + 1] = 2;
  }
  for (let k = 0; k < 4; k++) {
    const bx = 5 + (rnd() % 22), by = 5 + (rnd() % 22);
    if (Math.abs(bx - 16) + Math.abs(by - 16) > 5) {
      arena[by * MAPW + bx] = 3;
      if (bx + 1 < MAPW - 1) arena[by * MAPW + bx + 1] = 3;
      if (by + 1 < MAPH - 1) arena[(by + 1) * MAPW + bx] = 3;
    }
  }
}
function tileAt(mx, my) {
  if (mx < 0 || my < 0 || mx >= MAPW || my >= MAPH) return 1;
  return arena[my * MAPW + mx];
}

function arenaTexel(tile, tx, ty) {
  let c;
  if (tile === 1) {
    const seam = (ty % 16 < 2) || ((tx + Math.floor(ty / 16) * 8) % 32 < 2);
    const light = (ty % 16 === 7) && (tx % 16 > 4) && (tx % 16 < 11);
    c = seam ? rgb(22, 14, 36) : (light ? rgb(190, 120, 255) : rgb(74, 46, 112));
  } else if (tile === 2) {
    const seam = (tx % 16 < 2) || (ty % 16 < 2);
    c = seam ? rgb(16, 22, 38) : rgb(60, 92, 140);
  } else {
    const vein = ((tx * 3 + ty * 5) % 23) < 2;
    c = vein ? rgb(180, 255, 240) : rgb(26, 118, 104);
  }
  let h = (Math.imul(tx, 73856093) ^ Math.imul(ty, 19349663) ^ Math.imul(tile, 83492791)) >>> 0;
  h ^= h >>> 13; h = Math.imul(h, 2654435761) >>> 0; h ^= h >>> 16;
  const n = (h & 15) - 8;
  return rgb(((c >> 16) & 255) + n, ((c >> 8) & 255) + n, (c & 255) + n);
}

const px = new Uint32Array(W * H);
const zbuf = new Float32Array(W);

function render(ang, bob) {
  const x0 = 16.5, y0 = 16.5;
  const dirx = Math.cos(ang), diry = Math.sin(ang);
  const planex = -diry * FOV_TAN, planey = dirx * FOV_TAN;
  const horizon = H * 0.5 + Math.floor(Math.sin(bob) * 2.5);
  for (let x = 0; x < W; x++) {
    const camx = 2.0 * x / W - 1.0;
    const rdx = dirx + planex * camx, rdy = diry + planey * camx;
    let mapx = x0 | 0, mapy = y0 | 0;
    const ddX = rdx === 0 ? 1e30 : Math.abs(1.0 / rdx);
    const ddY = rdy === 0 ? 1e30 : Math.abs(1.0 / rdy);
    const stepx = rdx < 0 ? -1 : 1, stepy = rdy < 0 ? -1 : 1;
    let sdx = (rdx < 0 ? (x0 - mapx) : (mapx + 1 - x0)) * ddX;
    let sdy = (rdy < 0 ? (y0 - mapy) : (mapy + 1 - y0)) * ddY;
    let side = 0, tile = 1, guard = 0;
    while (guard++ < 64) {
      if (sdx < sdy) { sdx += ddX; mapx += stepx; side = 0; }
      else { sdy += ddY; mapy += stepy; side = 1; }
      if (tileAt(mapx, mapy)) { tile = tileAt(mapx, mapy); break; }
    }
    let dist = side === 0 ? (sdx - ddX) : (sdy - ddY);
    if (dist < 0.05) dist = 0.05;
    zbuf[x] = dist;
    const lineH = (H / dist + 0.5) | 0;
    const ytop = (horizon - lineH * 0.5) | 0, ybot = (horizon + lineH * 0.5) | 0;
    let wallX = side === 0 ? y0 + dist * rdy : x0 + dist * rdx;
    wallX -= Math.floor(wallX);
    let texX = ((wallX * 64.0) | 0) & 63;
    if ((side === 0 && rdx > 0) || (side === 1 && rdy < 0)) texX = 63 - texX;
    const shade_f = (side === 1 ? 0.7 : 1.0) * (1.0 / (1.0 + dist * dist * 0.015));
    const step = 64.0 / lineH;
    const ys = ytop < 0 ? 0 : ytop, ye = ybot > H ? H : ybot;
    for (let y = 0; y < ys; y++) {
      const t2 = horizon > 0 ? y / horizon : 0;
      px[y * W + x] = mixc(rgb(6, 6, 16), rgb(28, 20, 52), t2);
    }
    for (let y = ye < H ? ye : H; y < H; y++) {
      const t2 = (y - horizon) / (H - horizon + 1);
      const rowDist = (H * 0.5) / (y - horizon + 1);
      const wx = x0 + rdx * rowDist, wy = y0 + rdy * rowDist;
      const fx = wx - Math.floor(wx), fy = wy - Math.floor(wy);
      let base = mixc(rgb(34, 28, 56), rgb(12, 10, 22), t2);
      if (fx < 0.04 || fy < 0.04) base = mixc(base, rgb(110, 80, 180), 1.0 - t2 * 0.6);
      px[y * W + x] = base;
    }
    let texpos = (ys - horizon + lineH * 0.5) * step;
    for (let y = ys; y < ye; y++) {
      const ty = (texpos | 0) & 63;
      texpos += step;
      px[y * W + x] = shade(arenaTexel(tile, texX, ty), shade_f);
    }
  }
}

function hashPixels() {
  let h = 2166136261;
  for (let i = 0; i < px.length; i += 13) { h ^= px[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

const frames = Number(process.argv[2] || 300);
genArena(0x1A57D30F);
let bob = 0;
for (let i = 0; i < 3; i++) { render(0.2 + i * 0.1, bob); bob += 0.05; }
const t0 = process.hrtime.bigint();
for (let i = 0; i < frames; i++) {
  render(0.2 + i * 0.01 * Math.PI, bob);
  bob += 0.05;
}
const dt = Number(process.hrtime.bigint() - t0) / 1e9;
const msPerFrame = dt * 1000.0 / frames;
console.log(JSON.stringify({
  impl: "node-baseline", workload: "last-drop wall raycast + floor grid 960x600 (boss/bullet/particle sim + sprites/HUD omitted)",
  frames, seconds: +dt.toFixed(4), ms_per_frame: +msPerFrame.toFixed(3),
  fps: +(frames / dt).toFixed(1), hash: hashPixels().toString(16).padStart(8, "0")
}));
