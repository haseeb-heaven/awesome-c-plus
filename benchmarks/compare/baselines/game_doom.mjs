// Node.js (V8) baseline for doom-cplus: port of the 960x600 software raycast
// wall + floor + ceiling pass from games/doom-cplus/src/doom_engine.cp.
// Game simulation, sprites, weapon and HUD are not ported; the camera rotates
// across frames so the wall pass does the same per-frame work as the game.
// Usage: node game_doom.mjs [frames]

const W = 960, H = 600, TEX = 64, FOV_TAN = 0.72;
const TEXMASK = TEX - 1;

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

const MAP = [
  "111111111111111111111111",
  "1......................1",
  "1..2222........3333....1",
  "1..2...........3.......1",
  "1..2...........3...44..1",
  "1..............3...4...1",
  "1......2222....3...4...1",
  "1......2...........4...1",
  "1......2...............1",
  "1......................1",
  "1....3333.....4444.....1",
  "1....3........4........1",
  "1....3........4........1",
  "1....3........4444.....1",
  "1......................1",
  "1..4444.......2222.....1",
  "1..4..............2....1",
  "1..4..............2....1",
  "1..4..............2....1",
  "1..4444.......2222.....1",
  "1......................1",
  "1.....333333333333.....1",
  "1......................1",
  "111111111111111111111111"
];
const MAPW = 24, MAPH = 24;
const MAPI = new Uint8Array(MAPW * MAPH);
for (let y = 0; y < MAPH; y++) for (let x = 0; x < MAPW; x++) {
  const ch = MAP[y].charCodeAt(x);
  MAPI[y * MAPW + x] = ch === 46 ? 0 : ch - 48;
}
function tileAt(mx, my) {
  if (mx < 0 || my < 0 || mx >= MAPW || my >= MAPH) return 1;
  return MAPI[my * MAPW + mx];
}

const tex = new Uint32Array(TEX * TEX * 4);
function buildTextures() {
  for (let t = 0; t < 4; t++) for (let y = 0; y < TEX; y++) for (let x = 0; x < TEX; x++) {
    let h = (Math.imul(x, 73856093) ^ Math.imul(y, 19349663) ^ Math.imul(t + 1, 83492791)) >>> 0;
    h ^= h >>> 13; h = Math.imul(h, 2654435761) >>> 0; h ^= h >>> 16;
    const noise = (h & 31) - 16;
    let c;
    if (t === 0) {
      const mortar = (y % 16 < 2) || ((x + Math.floor(y / 16) * 8) % 32 < 2);
      c = mortar ? rgb(52, 52, 58) : rgb(128 + noise, 126 + noise, 130 + noise);
    } else if (t === 1) {
      const mortar = (y % 12 < 2) || ((x + Math.floor(y / 12) * 8) % 24 < 2);
      c = mortar ? rgb(46, 22, 22) : rgb(150 + noise, 48 + noise / 2, 40 + noise / 2);
    } else if (t === 2) {
      const seam = (x % 16 === 0) || (y % 16 === 0);
      const light = (y % 16 === 7) && (x % 16 > 4) && (x % 16 < 11);
      c = seam ? rgb(22, 28, 46) : (light ? rgb(70, 220, 240) : rgb(42 + noise / 2, 58 + noise / 2, 98 + noise / 2));
    } else {
      const vein = ((x * 3 + y * 5) % 29) < 2;
      c = vein ? rgb(20, 60, 26) : rgb(46 + noise / 2, 150 + noise, 58 + noise / 2);
    }
    tex[(t * TEX + y) * TEX + x] = c;
  }
}

const px = new Uint32Array(W * H);
const zbuf = new Float32Array(W);

function render(ang, bob) {
  const x0 = 11.5, y0 = 11.5;
  const dirx = Math.cos(ang), diry = Math.sin(ang);
  const planex = -diry * FOV_TAN, planey = dirx * FOV_TAN;
  const horizon = H * 0.5 + Math.floor(Math.sin(bob) * 3.0);
  for (let x = 0; x < W; x++) {
    const camx = 2.0 * x / W - 1.0;
    const rdx = dirx + planex * camx, rdy = diry + planey * camx;
    let mapx = x0 | 0, mapy = y0 | 0;
    const ddX = rdx === 0 ? 1e30 : Math.abs(1.0 / rdx);
    const ddY = rdy === 0 ? 1e30 : Math.abs(1.0 / rdy);
    const stepx = rdx < 0 ? -1 : 1, stepy = rdy < 0 ? -1 : 1;
    let sdx = (rdx < 0 ? (x0 - mapx) : (mapx + 1 - x0)) * ddX;
    let sdy = (rdy < 0 ? (y0 - mapy) : (mapy + 1 - y0)) * ddY;
    let side = 0, tile = 0, guard = 0;
    while (guard++ < 64) {
      if (sdx < sdy) { sdx += ddX; mapx += stepx; side = 0; }
      else { sdy += ddY; mapy += stepy; side = 1; }
      tile = tileAt(mapx, mapy);
      if (tile > 0) break;
    }
    let dist = side === 0 ? (sdx - ddX) : (sdy - ddY);
    if (dist < 0.05) dist = 0.05;
    zbuf[x] = dist;
    const lineH = (H / dist) | 0;
    const ytop = (horizon - lineH * 0.5) | 0, ybot = (horizon + lineH * 0.5) | 0;
    let wallX = side === 0 ? y0 + dist * rdy : x0 + dist * rdx;
    wallX -= Math.floor(wallX);
    let texX = (wallX * TEX) | 0;
    if ((side === 0 && rdx > 0) || (side === 1 && rdy < 0)) texX = TEX - 1 - texX;
    let t = tile - 1; if (t < 0) t = 0; if (t > 3) t = 3;
    const shade_f = (side === 1 ? 0.72 : 1.0) * (1.0 / (1.0 + dist * dist * 0.02));
    const step = TEX / lineH;
    const ys = ytop < 0 ? 0 : ytop;
    const ye = ybot > H ? H : ybot;
    for (let y = 0; y < ys; y++) {
      const t2 = horizon > 0 ? y / horizon : 0;
      px[y * W + x] = mixc(rgb(12, 12, 20), rgb(58, 56, 66), t2);
    }
    for (let y = ye < H ? ye : H; y < H; y++) {
      const t2 = (y - horizon) / (H - horizon + 1);
      px[y * W + x] = mixc(rgb(46, 43, 40), rgb(86, 78, 66), t2);
    }
    let texpos = (ys - horizon + lineH * 0.5) * step;
    for (let y = ys; y < ye; y++) {
      const ty = (texpos | 0) & TEXMASK;
      texpos += step;
      const c = tex[(t * TEX + ty) * TEX + texX];
      px[y * W + x] = shade(c, shade_f);
    }
  }
}

function hashPixels() {
  let h = 2166136261;
  for (let i = 0; i < px.length; i += 13) { h ^= px[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

const frames = Number(process.argv[2] || 300);
buildTextures();
let bob = 0;
// warm-up
for (let i = 0; i < 3; i++) { render(0.2 + i * 0.1, bob); bob += 0.05; }
const t0 = process.hrtime.bigint();
for (let i = 0; i < frames; i++) {
  render(0.2 + i * 0.01 * Math.PI, bob);
  bob += 0.05;
}
const dt = Number(process.hrtime.bigint() - t0) / 1e9;
const msPerFrame = dt * 1000.0 / frames;
console.log(JSON.stringify({
  impl: "node-baseline", workload: "doom-cplus wall+floor+ceiling raycast pass 960x600 (game sim/sprites/HUD omitted)",
  frames, seconds: +dt.toFixed(4), ms_per_frame: +msPerFrame.toFixed(3),
  fps: +(frames / dt).toFixed(1), hash: hashPixels().toString(16).padStart(8, "0")
}));
