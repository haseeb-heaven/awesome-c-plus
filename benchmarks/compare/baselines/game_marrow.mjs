// Node.js (V8) baseline for marrow-diorama: port of world generation + the
// 480x300 voxel DDA raytrace upscaled 2x to 960x600 from
// games-3d/marrow-diorama/src/main.cp. HUD and chunk mesher are not ported.
// Usage: node game_marrow.mjs [frames]

const WX = 64, WY = 32, WZ = 24, W = 960, H = 600, RW = 480, RH = 300;
const BLOCK_COLORS = [0x000000, 0x5DA044, 0x7A5A3A, 0x8B8F96, 0xD9C98A, 0x2F7FD0, 0x7B5230, 0x3E8A3A, 0xB65A48, 0xE8C14A];

function rgb(r, g, b) {
  r = r < 0 ? 0 : r > 255 ? 255 : r;
  g = g < 0 ? 0 : g > 255 ? 255 : g;
  b = b < 0 ? 0 : b > 255 ? 255 : b;
  return (r << 16) | (g << 8) | b;
}
function shade(c, k) { return rgb(((c >> 16) & 255) * k, ((c >> 8) & 255) * k, (c & 255) * k); }
function mixc(a, b, t) {
  if (t < 0) t = 0; if (t > 1) t = 1;
  const ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
  const br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
  return rgb(ar + (br - ar) * t, ag + (bg - ag) * t, ab + (bb - ab) * t);
}

const vox = new Uint8Array(WX * WY * WZ);
function voxGet(x, y, z) {
  if (x < 0 || y < 0 || z < 0 || x >= WX || y >= WY || z >= WZ) return 0;
  return vox[(z * WY + y) * WX + x];
}
function voxSet(x, y, z, v) {
  if (x < 0 || y < 0 || z < 0 || x >= WX || y >= WY || z >= WZ) return;
  vox[(z * WY + y) * WX + x] = v;
}
function hash3(x, y, z) {
  let h = (Math.imul(x, 374761393) + Math.imul(y, 668265263) + Math.imul(z, 2246822519)) >>> 0;
  h = Math.imul(h ^ (h >>> 13), 1274126177) >>> 0;
  return (h ^ (h >>> 16)) >>> 0;
}
let rng = 0;
function wrnd() { rng ^= rng << 13; rng >>>= 0; rng ^= rng >>> 17; rng ^= rng << 5; rng >>>= 0; return rng; }
function terrainHeight(x, y) {
  const h = 8.0 + 3.6 * Math.sin(x * 0.17) + 2.8 * Math.cos(y * 0.21)
    + 2.2 * Math.sin((x + y) * 0.12) + 1.4 * Math.cos((x - y) * 0.23);
  const n = (hash3(x, y, 7) % 3) - 1;
  return h + n * 0.5;
}
function worldInit(seed) {
  rng = (seed ^ 0x9E3779B9) >>> 0;
  for (let y = 0; y < WY; y++) for (let x = 0; x < WX; x++) {
    const hf = terrainHeight(x, y);
    let h = Math.floor(hf);
    if (h < 2) h = 2; if (h > WZ - 6) h = WZ - 6;
    for (let z = 0; z < h; z++) {
      let type = 3;
      if (z === h - 1) type = h <= 6 ? 4 : 1;
      else if (z >= h - 3) type = h <= 6 ? 4 : 2;
      voxSet(x, y, z, type);
    }
    if (h <= 5) for (let z = h; z < 6; z++) voxSet(x, y, z, 5);
  }
  for (let k = 0; k < 26; k++) {
    const tx = 2 + (wrnd() % (WX - 4)); const ty = 2 + (wrnd() % (WY - 4));
    const h = Math.floor(terrainHeight(tx, ty));
    if (h <= 6 || h > WZ - 8) continue;
    if (voxGet(tx, ty, h - 1) !== 1) continue;
    const th = 3 + (wrnd() % 2);
    for (let z = 0; z < th; z++) voxSet(tx, ty, h + z, 6);
    const top = h + th;
    for (let dz = 0; dz < 2; dz++) for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
      if (Math.abs(dx) + Math.abs(dy) + dz > 2) continue;
      if (dx === 0 && dy === 0 && dz === 0) continue;
      if (voxGet(tx + dx, ty + dy, top + dz) === 0) voxSet(tx + dx, ty + dy, top + dz, 7);
    }
  }
}

function raycast(ox, oy, oz, dx, dy, dz, maxSteps) {
  let x = Math.floor(ox), y = Math.floor(oy), z = Math.floor(oz);
  const sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
  const tdx = Math.abs(dx) < 1e-8 ? 1e30 : Math.abs(1.0 / dx);
  const tdy = Math.abs(dy) < 1e-8 ? 1e30 : Math.abs(1.0 / dy);
  const tdz = Math.abs(dz) < 1e-8 ? 1e30 : Math.abs(1.0 / dz);
  let tmx = dx > 0 ? (x + 1 - ox) * tdx : (ox - x) * tdx;
  let tmy = dy > 0 ? (y + 1 - oy) * tdy : (oy - y) * tdy;
  let tmz = dz > 0 ? (z + 1 - oz) * tdz : (oz - z) * tdz;
  let t = 0, face = -1;
  let tmax = 1e30;
  if (Math.abs(dx) > 1e-8) { const t1 = (dx > 0 ? WX - ox : -ox) / dx; if (t1 < tmax) tmax = t1; }
  if (Math.abs(dy) > 1e-8) { const t1 = (dy > 0 ? WY - oy : -oy) / dy; if (t1 < tmax) tmax = t1; }
  if (Math.abs(dz) > 1e-8) { const t1 = (dz > 0 ? WZ - oz : -oz) / dz; if (t1 < tmax) tmax = t1; }
  if (tmax > 220) tmax = 220;
  for (let s = 0; s < maxSteps; s++) {
    if (t > tmax) break;
    if (x >= 0 && y >= 0 && z >= 0 && x < WX && y < WY && z < WZ) {
      const b = vox[(z * WY + y) * WX + x];
      if (b !== 0) {
        return { hit: 1, x, y, z, t, nx: face === 0 ? -sx : 0, ny: face === 1 ? -sy : 0, nz: face === 2 ? -sz : 0 };
      }
    }
    if (tmx < tmy && tmx < tmz) { t = tmx; tmx += tdx; x += sx; face = 0; }
    else if (tmy < tmz) { t = tmy; tmy += tdy; y += sy; face = 1; }
    else { t = tmz; tmz += tdz; z += sz; face = 2; }
  }
  return { hit: 0, x: 0, y: 0, z: 0, t: 0, nx: 0, ny: 0, nz: 0 };
}

function faceShade(c, nx, ny, nz, dist) {
  let k = 0.62;
  if (nz > 0) k = 1.0; else if (nz < 0) k = 0.42;
  else if (nx !== 0) k = 0.80; else if (ny !== 0) k = 0.68;
  const s = shade(c, k);
  let fog = dist / 90.0; if (fog > 0.55) fog = 0.55;
  return mixc(s, rgb(120, 170, 225), fog);
}

const low = new Uint32Array(RW * RH);
const fb = new Uint32Array(W * H);

function render(cam) {
  const cp = Math.cos(cam.pitch), sp = Math.sin(cam.pitch);
  const px0 = cam.tx - Math.cos(cam.yaw) * cp * cam.dist;
  const py0 = cam.ty - Math.sin(cam.yaw) * cp * cam.dist;
  const pz0 = cam.tz + sp * cam.dist;
  let fx = cam.tx - px0, fy = cam.ty - py0, fz = cam.tz - pz0;
  let fl = Math.sqrt(fx * fx + fy * fy + fz * fz); if (fl < 1e-5) fl = 1e-5;
  fx /= fl; fy /= fl; fz /= fl;
  let rl = Math.sqrt(fx * fx + fy * fy); if (rl < 1e-5) rl = 1e-5;
  const rx = fy / rl, ry = -fx / rl, rz = 0;
  const ux = ry * fz - rz * fy, uy = rz * fx - rx * fz, uz = rx * fy - ry * fx;
  const tanh = 0.58, aspect = RW / RH;
  for (let sy = 0; sy < RH; sy++) {
    const v = (1.0 - 2.0 * (sy + 0.5) / RH) * tanh;
    const off = sy * RW;
    for (let sx = 0; sx < RW; sx++) {
      const u = (2.0 * (sx + 0.5) / RW - 1.0) * tanh * aspect;
      let dx = fx + rx * u + ux * v, dy = fy + ry * u + uy * v, dz = fz + rz * u + uz * v;
      const dl = 1.0 / Math.sqrt(dx * dx + dy * dy + dz * dz);
      dx *= dl; dy *= dl; dz *= dl;
      const hit = raycast(px0, py0, pz0, dx, dy, dz, 160);
      if (!hit.hit) {
        const k = sy / RH;
        let sky = mixc(rgb(120, 176, 232), rgb(196, 224, 248), k);
        const sun = Math.max(0, dx * 0.45 + dy * 0.35 + dz * 0.82);
        sky = mixc(sky, rgb(255, 240, 200), sun > 0.93 ? (sun - 0.93) * 8.0 : 0.0);
        low[off + sx] = sky;
      } else {
        const b = vox[(hit.z * WY + hit.y) * WX + hit.x];
        let c = BLOCK_COLORS[b < 10 ? b : 0];
        if (((hit.x + hit.y + hit.z) & 1) === 0) c = shade(c, 0.94);
        low[off + sx] = faceShade(c, hit.nx, hit.ny, hit.nz, hit.t);
      }
    }
  }
  for (let y = 0; y < RH; y++) {
    const r0 = (y * 2) * W, r1 = (y * 2 + 1) * W;
    for (let x = 0; x < RW; x++) {
      const c = low[y * RW + x];
      fb[r0 + x * 2] = c; fb[r0 + x * 2 + 1] = c;
      fb[r1 + x * 2] = c; fb[r1 + x * 2 + 1] = c;
    }
  }
}

function hashPixels() {
  let h = 2166136261;
  for (let i = 0; i < fb.length; i += 13) { h ^= fb[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

const frames = Number(process.argv[2] || 30);
worldInit(0xD10A0001);
const cam = { tx: 32, ty: 16, tz: 9, yaw: 0.78, pitch: 0.46, dist: 30.0 };
render(cam);
const t0 = process.hrtime.bigint();
for (let i = 0; i < frames; i++) render(cam);
const dt = Number(process.hrtime.bigint() - t0) / 1e9;
console.log(JSON.stringify({
  impl: "node-baseline", workload: "marrow-diorama voxel DDA raytrace 480x300 + 2x upscale to 960x600 (HUD/mesher omitted)",
  frames, seconds: +dt.toFixed(4), ms_per_frame: +(dt * 1000.0 / frames).toFixed(3),
  fps: +(frames / dt).toFixed(1), hash: hashPixels().toString(16).padStart(8, "0")
}));
