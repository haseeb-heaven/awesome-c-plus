/*
 * smoke.mjs — run every C+ WebAssembly module under Node to prove it loads and
 * behaves. Used by tests/wasm/test_wasm.py when node is on PATH.
 *
 *   node tests/wasm/smoke.mjs [path-to-web/wasm]
 */
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '..', '..');
const wasmDir = process.argv[2] || path.join(root, 'web', 'wasm');

const GAMES = ['formula', 'snake', 'maze-3d', 'retro-maze-3d', 'pacman', 'tic-tac-toe'];
const APPS = ['uq', 'cpython', 'cplusdb', 'mu', 'cpip', 'devbox', 'sysbench', 'sysmon'];

const enc = new TextEncoder();
const dec = new TextDecoder();
let failures = 0;

function check(name, cond, detail) {
  if (cond) console.log(`  PASS ${name}${detail ? ' — ' + detail : ''}`);
  else { console.log(`  FAIL ${name}${detail ? ' — ' + detail : ''}`); failures++; }
}

const compiled = {};
function moduleFor(name) {
  if (!compiled[name]) compiled[name] = new WebAssembly.Module(fs.readFileSync(path.join(wasmDir, name + '.wasm')));
  return compiled[name];
}
const imports = { env: { now_ms: () => (typeof performance !== 'undefined' ? performance.now() : Date.now()) } };

async function instantiate(name) {
  const instance = await WebAssembly.instantiate(moduleFor(name), imports);
  return instance.exports;
}

async function testGame(name) {
  const e = await instantiate(name);
  for (const sym of ['cp_init', 'cp_reset', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash'])
    if (typeof e[sym] !== 'function') { check(`${name} exports ${sym}`, false); return; }
  const n = e.cp_init();
  const w = e.cp_w(), h = e.cp_h();
  check(`${name} init`, n === w * h && w > 0 && h > 0, `${w}x${h}`);
  const held = (1 << 4) | (1 << 3); // W + arrow right
  if (name === 'retro-maze-3d') e.cp_frame(1 / 60, 0, 1 << 23); // Enter starts the run from the title menu
  if (name === 'pacman') {
    // pacman opens on the arcade attract screen: press any key, wait for the
    // prelude + READY! (280 ticks), then the maze and actors are on screen
    e.cp_frame(1 / 60, 0, 1 << 23);
    for (let i = 0; i < 300; i++) e.cp_frame(1 / 60, 0, 0);
  }
  const h0 = e.cp_hash() >>> 0;
  for (let i = 0; i < 20; i++) e.cp_frame(1 / 60, held, 0);
  const h1 = e.cp_hash() >>> 0;
  const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  const colors = new Set();
  let alphaOk = true;
  for (let i = 0; i < fb.length; i += 4 * 101) {
    colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
    if (fb[i + 3] !== 255) alphaOk = false;
  }
  // pacman uses the exact arcade palette (black, maze blue, pale pellets,
  // Pac-Man yellow and the four ghost colours + white text): 11 colours
  const minColors = name === 'pacman' ? 8 : 24;
  check(`${name} renders`, colors.size >= minColors && alphaOk, `distinct=${colors.size}`);
  check(`${name} advances`, h0 !== h1, `hash ${h0.toString(16)} -> ${h1.toString(16)}`);
  if (typeof e.cp_sound === 'function') {
    let events = 0;
    for (let i = 0; i < 120; i++) { e.cp_frame(1 / 60, held, 0); if (e.cp_sound()) events++; }
    check(`${name} audio events`, events > 0, `events=${events}`);
  }
}

async function testDoom() {
  const e = await instantiate('doom');
  for (const sym of ['cp_wad_ptr', 'cp_load_wad', 'cp_init', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h',
    'cp_tic', 'cp_mode', 'cp_level', 'cp_px', 'cp_py', 'cp_audio_ptr', 'cp_audio_frames'])
    if (typeof e[sym] !== 'function') { check(`doom exports ${sym}`, false); return; }
  const wad = fs.readFileSync(path.join(wasmDir, 'doom1.wad'));
  new Uint8Array(e.memory.buffer, e.cp_wad_ptr(), wad.length).set(wad);
  check('doom loads WAD', e.cp_load_wad(wad.length) === 0 && wad.length === 4196020, `${wad.length} bytes`);
  const w = e.cp_w(), h = e.cp_h();
  check('doom init', e.cp_init() === w * h && w === 320 && h === 200, `${w}x${h}`);
  const tick = (n, held = 0, pressed = 0) => {
    for (let i = 0; i < n; i++) e.cp_frame(1 / 35, held, i === 0 ? pressed : 0);
  };
  const distinct = () => {
    const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
    const colors = new Set();
    let alphaOk = true;
    for (let i = 0; i < fb.length; i += 4 * 101) {
      colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
      if (fb[i + 3] !== 255) alphaOk = false;
    }
    return { colors: colors.size, alphaOk };
  };
  tick(60);
  const title = distinct();
  check('doom title screen', e.cp_mode() === 0 && e.cp_tic() >= 60, `mode=${e.cp_mode()} tic=${e.cp_tic()}`);
  check('doom title renders', title.colors >= 24 && title.alphaOk, `distinct=${title.colors}`);
  const ENTER = 1 << 23;
  e.cp_frame(1 / 35, ENTER, ENTER);
  tick(4);
  check('doom skill menu', e.cp_mode() === 1, `mode=${e.cp_mode()}`);
  e.cp_frame(1 / 35, ENTER, ENTER);
  tick(60);
  check('doom starts E1M1', e.cp_mode() === 2 && e.cp_level() === 1 && e.cp_hp() === 100,
    `mode=${e.cp_mode()} level=${e.cp_level()} hp=${e.cp_hp()}`);
  const x0 = e.cp_px(), y0 = e.cp_py();
  tick(35, 1 << 4);
  const moved = Math.hypot(e.cp_px() - x0, e.cp_py() - y0);
  check('doom moves forward (W)', moved > 50, `moved=${moved.toFixed(1)}`);
  tick(35, 1 << 3);
  check('doom turns (right arrow)', typeof e.cp_pa === 'function' && Math.abs(e.cp_pa()) > 0.01);
  const play = distinct();
  check('doom gameplay renders', play.colors >= 24 && play.alphaOk, `distinct=${play.colors}`);
  const n = e.cp_audio_frames();
  const aud = new Float32Array(e.memory.buffer, e.cp_audio_ptr(), n * 2);
  let peak = 0;
  for (let i = 0; i < aud.length; i++) peak = Math.max(peak, Math.abs(aud[i]));
  check('doom audio block', n === 1260 && aud.length === 2520 && peak > 0 && peak <= 2, `peak=${peak.toFixed(3)}`);
}

/* formula is the 3D Formula Blood port: title -> garage -> grid -> race, then
 * hold the throttle and steer and confirm the car is actually moving. */
async function testFormula3D() {
  const e = await instantiate('formula');
  for (const sym of ['cp_mode', 'cp_speed', 'cp_yaw', 'cp_lat', 'cp_turn'])
    if (typeof e[sym] !== 'function') { check(`formula exports ${sym}`, false); return; }
  const w = e.cp_w(), h = e.cp_h();
  const n = e.cp_init();
  check('formula 3D init', n === w * h && w === 960 && h === 540, `${w}x${h}`);
  const mode = () => e.cp_mode();
  const ENTER = 1 << 23, W_KEY = 1 << 4, RIGHT = 1 << 3, SHIFT = 1 << 9, C_KEY = 1 << 30, ESC = 1 << 25;
  for (let i = 0; i < 40; i++) e.cp_frame(1 / 60, 0, 0); // title screen paints the hero car
  e.cp_frame(1 / 60, 0, ENTER);
  check('formula title -> garage', mode() === 1, `mode=${mode()}`);
  for (let i = 0; i < 20; i++) e.cp_frame(1 / 60, 0, 0); // the garage accepts Enter at clock > 0.3s
  e.cp_frame(1 / 60, 0, ENTER);
  check('formula garage starts session', mode() === 2, `mode=${mode()}`);
  let frames = 0;
  while (mode() !== 3 && frames < 60 * 20) { e.cp_frame(0.05, 0, 0); frames++; }
  check('formula lights out -> race', mode() === 3, `mode=${mode()} after ${frames} frames`);
  // the player's car (chase view, bottom centre) must be a solid team-red body:
  // a z-buffer that interpolates depth with the wrong barycentrics hides it
  for (let i = 0; i < 150; i++) e.cp_frame(1 / 60, W_KEY, 0);
  const carFb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  let body = 0, box = 0;
  for (let y = 320; y < 450; y++) {
    for (let x = 400; x < 560; x++) {
      const i = (y * w + x) * 4;
      box++;
      if (carFb[i] > 120 && carFb[i + 1] < 90 && carFb[i + 2] < 110) body++;
    }
  }
  const fill = body / box;
  check('formula player car renders fully', fill > 0.40, `body fill ${fill.toFixed(3)}`);
  const h0 = e.cp_hash() >>> 0;
  let top = 0;
  for (let i = 0; i < 240; i++) {
    const held = W_KEY | (i > 120 ? RIGHT : 0) | (i > 180 ? SHIFT : 0);
    const pressed = i === 5 ? C_KEY : (i === 8 ? ESC : (i === 10 ? ESC : 0));
    e.cp_frame(1 / 60, held, pressed);
    if (e.cp_speed() > top) top = e.cp_speed();
  }
  const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  const colors = new Set();
  let alphaOk = true;
  for (let i = 0; i < fb.length; i += 4 * 101) {
    colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
    if (fb[i + 3] !== 255) alphaOk = false;
  }
  check('formula 3D race renders', colors.size >= 24 && alphaOk, `distinct=${colors.size}`);
  check('formula 3D car drives', top > 20 && e.cp_speed() > 0, `top=${top} km/h, now=${e.cp_speed()}`);
  check('formula 3D scene animates', h0 !== (e.cp_hash() >>> 0), `hash ${h0.toString(16)} -> ${(e.cp_hash() >>> 0).toString(16)}`);

  // steering: ArrowLeft/A must turn left (positive turn, drifting to +lat),
  // ArrowRight/D right. The browser build used to have the pedal signs swapped.
  const LEFT = 1 << 2, A_KEY = 1 << 5, D_KEY = 1 << 7;
  const hold = (n, keys) => { for (let i = 0; i < n; i++) e.cp_frame(1 / 60, keys, 0); };
  hold(20, W_KEY);
  const lat0 = e.cp_lat();
  hold(45, W_KEY | LEFT);
  const leftTurn = e.cp_turn(), leftLat = e.cp_lat();
  hold(45, W_KEY | RIGHT);
  const rightTurn = e.cp_turn(), rightLat = e.cp_lat();
  check('formula ArrowLeft steers left', leftTurn > 0.5 && leftLat > lat0, `turn=${leftTurn.toFixed(2)} lat ${lat0.toFixed(2)}->${leftLat.toFixed(2)}`);
  check('formula ArrowRight steers right', rightTurn < -0.5 && rightLat < leftLat, `turn=${rightTurn.toFixed(2)} lat ${leftLat.toFixed(2)}->${rightLat.toFixed(2)}`);
  hold(20, W_KEY | A_KEY);
  const aTurn = e.cp_turn();
  hold(20, W_KEY | D_KEY);
  const dTurn = e.cp_turn();
  check('formula A steers left, D steers right', aTurn > 0.5 && dTurn < -0.5, `A=${aTurn.toFixed(2)} D=${dTurn.toFixed(2)}`);
}


/* neon-breakout: launch the ball with Space, let it hit the brick grid. */
async function testNeonBreakout() {
  const e = await instantiate('neon-breakout');
  for (const sym of ['cp_init', 'cp_reset', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash', 'cp_sound', 'cp_score'])
    if (typeof e[sym] !== 'function') { check(`neon-breakout exports ${sym}`, false); return; }
  const n = e.cp_init();
  const w = e.cp_w(), h = e.cp_h();
  check('neon-breakout init', n === w * h && w === 800 && h === 600, `${w}x${h}`);
  const h0 = e.cp_hash() >>> 0;
  e.cp_frame(1 / 60, 0, 1 << 8); // launch
  const h1 = e.cp_hash() >>> 0;
  let sounds = 0;
  for (let i = 0; i < 300; i++) { e.cp_frame(1 / 60, 0, 0); if (e.cp_sound()) sounds++; }
  const score = e.cp_score();
  check('neon-breakout launches and scores on bricks', e.cp_hash() !== h0 && h1 !== h0 && score > 0, `score=${score}`);
  check('neon-breakout emits sound events', sounds > 0, `events=${sounds}`);
  const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  const colors = new Set();
  let alphaOk = true;
  for (let i = 0; i < fb.length; i += 4 * 101) {
    colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
    if (fb[i + 3] !== 255) alphaOk = false;
  }
  check('neon-breakout renders', colors.size >= 24 && alphaOk, `distinct=${colors.size}`);
  // paddle responds to arrows, R restarts
  const h2 = e.cp_hash() >>> 0;
  for (let i = 0; i < 20; i++) e.cp_frame(1 / 60, 1 << 2, 0);
  check('neon-breakout left arrow moves the paddle', e.cp_hash() !== h2);
  e.cp_frame(1 / 60, 0, 1 << 12);
  check('neon-breakout R resets the score', e.cp_score() === 0, `score=${e.cp_score()}`);
}

/* sky-dash: endless rooftop runner, auto-scrolls and jumps on Space. */
async function testSkyDash() {
  const e = await instantiate('sky-dash');
  for (const sym of ['cp_init', 'cp_reset', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash', 'cp_sound', 'cp_score'])
    if (typeof e[sym] !== 'function') { check(`sky-dash exports ${sym}`, false); return; }
  const n = e.cp_init();
  const w = e.cp_w(), h = e.cp_h();
  check('sky-dash init', n === w * h && w === 960 && h === 540, `${w}x${h}`);
  const h0 = e.cp_hash() >>> 0;
  e.cp_frame(1 / 60, 0, 1 << 8);
  let sounds = 0, scored = 0;
  for (let i = 0; i < 600; i++) {
    e.cp_frame(1 / 60, 0, i % 60 === 0 ? 1 << 8 : 0);
    if (e.cp_sound()) sounds++;
    if (e.cp_score() > scored) scored = e.cp_score();
  }
  check('sky-dash runs and scores distance', scored > 0 && e.cp_hash() !== h0, `score=${scored}`);
  check('sky-dash emits sound events', sounds > 0, `events=${sounds}`);
  const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  const colors = new Set();
  let alphaOk = true;
  for (let i = 0; i < fb.length; i += 4 * 101) {
    colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
    if (fb[i + 3] !== 255) alphaOk = false;
  }
  check('sky-dash renders', colors.size >= 24 && alphaOk, `distinct=${colors.size}`);
  e.cp_frame(1 / 60, 0, 1 << 12); // R restarts
  check('sky-dash R resets the score', e.cp_score() === 0, `score=${e.cp_score()}`);
}

/* super-goose: 4-world platformer; run right, jump and pick a world. */
async function testSuperGoose() {
  const e = await instantiate('super-goose');
  for (const sym of ['cp_init', 'cp_reset', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash', 'cp_sound', 'cp_score', 'cp_world'])
    if (typeof e[sym] !== 'function') { check(`super-goose exports ${sym}`, false); return; }
  const n = e.cp_init();
  const w = e.cp_w(), h = e.cp_h();
  check('super-goose init', n === w * h && w === 960 && h === 540 && e.cp_world() === 1, `${w}x${h}`);
  const h0 = e.cp_hash() >>> 0;
  let sounds = 0, best = 0;
  for (let i = 0; i < 600; i++) {
    e.cp_frame(1 / 60, 1 << 3, i % 40 === 0 ? 1 << 8 : 0);
    if (e.cp_sound()) sounds++;
    if (e.cp_score() > best) best = e.cp_score();
  }
  check('super-goose runs, jumps and scores', best > 0 && e.cp_hash() !== h0, `score=${best}`);
  check('super-goose emits sound events', sounds > 0, `events=${sounds}`);
  e.cp_frame(1 / 60, 0, 1 << 16); // Digit2 -> world 2
  check('super-goose world selector', e.cp_world() === 2, `world=${e.cp_world()}`);
  e.cp_frame(1 / 60, 0, 1 << 15); // Digit1 -> back to world 1
  const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  const colors = new Set();
  let alphaOk = true;
  for (let i = 0; i < fb.length; i += 4 * 101) {
    colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
    if (fb[i + 3] !== 255) alphaOk = false;
  }
  check('super-goose renders', colors.size >= 24 && alphaOk && e.cp_world() === 1, `distinct=${colors.size}`);
}

/* voxel-runner: software-rasterised 3D cyber-highway runner. */
async function testVoxelRunner() {
  const e = await instantiate('voxel-runner');
  for (const sym of ['cp_init', 'cp_reset', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash', 'cp_sound', 'cp_score'])
    if (typeof e[sym] !== 'function') { check(`voxel-runner exports ${sym}`, false); return; }
  const n = e.cp_init();
  const w = e.cp_w(), h = e.cp_h();
  check('voxel-runner init', n === w * h && w === 960 && h === 600, `${w}x${h}`);
  const fb0 = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  const colors = new Set();
  let alphaOk = true;
  for (let i = 0; i < fb0.length; i += 4 * 101) {
    colors.add((fb0[i] << 16) | (fb0[i + 1] << 8) | fb0[i + 2]);
    if (fb0[i + 3] !== 255) alphaOk = false;
  }
  check('voxel-runner 3D scene renders', colors.size >= 24 && alphaOk, `distinct=${colors.size}`);
  // the cyan hover-craft sits bottom-centre: a cyan-ish pixel must be lit there
  let craft = 0;
  for (let y = 470; y < 590; y++) for (let x = 380; x < 580; x++) {
    const i = (y * w + x) * 4;
    if (fb0[i] < 120 && fb0[i + 1] > 120 && fb0[i + 2] > 150) craft++;
  }
  check('voxel-runner draws the player craft', craft > 400, `craft px=${craft}`);
  const h0 = e.cp_hash() >>> 0;
  let sounds = 0;
  for (let i = 0; i < 120; i++) {
    e.cp_frame(1 / 60, 0, i === 10 ? 1 << 2 : 0);
    if (e.cp_sound()) sounds++;
  }
  check('voxel-runner scrolls and scores', e.cp_score() >= 30 && e.cp_hash() !== h0, `score=${e.cp_score()}`);
  check('voxel-runner emits sound events', sounds > 0, `events=${sounds}`);
  e.cp_frame(1 / 60, 0, 1 << 12); // R restarts
  check('voxel-runner R resets the score', e.cp_score() === 0, `score=${e.cp_score()}`);
}

async function run(name, argv, { stdin = '', files = {} } = {}) {
  // a fresh instance per command: the C+ apps keep file-scope static state that
  // a long-lived instance would carry across runs
  const e = await instantiate(name);
  const mem = () => new Uint8Array(e.memory.buffer);
  e.shim_reset();
  const scratch = e.shim_scratch();
  for (const [p, content] of Object.entries(files)) {
    const pb = enc.encode(p + '\0');
    mem().set(pb, scratch + 4096);
    const db = enc.encode(content);
    mem().set(db, scratch + 8192);
    e.shim_vfs_put(scratch + 4096, scratch + 8192, db.length);
  }
  const ab = enc.encode(argv.join('\0') + '\0');
  mem().set(ab, scratch + 128 * 1024);
  e.shim_set_argv(scratch + 128 * 1024, ab.length);
  if (stdin) {
    const sb = enc.encode(stdin);
    mem().set(sb, scratch + 256 * 1024);
    e.shim_set_stdin(scratch + 256 * 1024, sb.length);
  }
  let rc = 0, trap = '';
  try { rc = e.shim_run(0, 0); } catch (err) { trap = String(err && err.message || err); }
  const out = dec.decode(mem().slice(e.shim_out_ptr(), e.shim_out_ptr() + e.shim_out_len()));
  const err = dec.decode(mem().slice(e.shim_err_ptr(), e.shim_err_ptr() + e.shim_err_len()));
  const filesOut = {};
  for (let i = 0; i < e.shim_vfs_count(); i++) {
    const np = e.shim_vfs_name(i);
    if (!np) continue;
    let end = np;
    while (mem()[end]) end++;
    const nm = dec.decode(mem().slice(np, end));
    const dp = e.shim_vfs_ptr(np), len = e.shim_vfs_len(np);
    if (dp && len >= 0) filesOut[nm] = dec.decode(mem().slice(dp, dp + len));
  }
  return { rc, out, err, trap, files: filesOut };
}

const PY = 'def fib(n):\n    return n if n < 2 else fib(n - 1) + fib(n - 2)\n\nprint(fib(10))\n';
const JSON_DOC = '{"project":"c-plus","wasm":true,"targets":["games","apps","cli"]}';
const YAML_DOC = 'name: c-plus\nversion: 0.3.3\ntags:\n  - wasm\n  - games\n';

async function testApps() {
  let r;
  r = await run('uq', ['uq', 'convert', '--from', 'json', '--to', 'yaml', '/in.json'], { files: { '/in.json': JSON_DOC } });
  check('uq json -> yaml', r.rc === 0 && r.out.includes('project: c-plus') && r.out.includes('- apps'), r.out.trim().split('\n')[0]);
  r = await run('uq', ['uq', 'get', 'targets[0]', '/in.json', '--raw'], { files: { '/in.json': JSON_DOC } });
  check('uq get path', r.rc === 0 && r.out.trim() === 'games', r.out.trim());
  r = await run('uq', ['uq', 'convert', '--from', 'yaml', '--to', 'toml', '/c.yaml'], { files: { '/c.yaml': YAML_DOC } });
  check('uq yaml -> toml', r.rc === 0 && r.out.includes('name = "c-plus"'), r.out.trim().split('\n')[0]);

  r = await run('cpython', ['cpython', '--stats', '/a.py'], { files: { '/a.py': PY } });
  check('cpython stats', r.rc === 0 && r.out.includes('tokens:') && r.out.includes('nodes:'), r.out.trim().replace(/\n/g, ' '));
  r = await run('cpython', ['cpython', '--json', '/a.py'], { files: { '/a.py': PY } });
  check('cpython json AST', r.rc === 0 && r.out.includes('"type":"Module"') && r.out.includes('"type":"FunctionDef"'));

  r = await run('cplusdb', ['cplusdb', 'init', '/db.cdb']);
  check('cplusdb init', r.rc === 0 && !!r.files['/db.cdb'] && r.out.includes('"latest_rev"'), r.out.trim());
  const db = r.files['/db.cdb'];
  r = await run('cplusdb', ['cplusdb', 'put', '/db.cdb', 'hello', '{"n":1}'], { files: { '/db.cdb': db } });
  check('cplusdb put', r.rc === 0 && r.out.includes('"rev":1') && !!r.files['/db.cdb'], r.out.trim());
  const db2 = r.files['/db.cdb'];
  r = await run('cplusdb', ['cplusdb', 'get', '/db.cdb', 'hello'], { files: { '/db.cdb': db2 } });
  check('cplusdb get round trip', r.rc === 0 && r.out.includes('"doc":{"n":1}'), r.out.trim());

  r = await run('mu', ['mu', '--mock', '-p', 'hello wasm']);
  check('mu --mock', r.rc === 0 && r.out.includes('Hello from mu mock!') && r.out.includes('hello wasm'), r.out.trim());

  r = await run('cpip', ['cpip', 'verify', '--target', '/site']);
  check('cpip verify', r.rc === 0 && r.out.includes('Nothing installed'), r.out.trim());

  r = await run('devbox', ['devbox', '--help']);
  check('devbox help', r.rc === 0 && r.out.includes('Developer Swiss-Army CLI'));
  r = await run('devbox', ['devbox', '--no-color', 'uuid', '-n', '2']);
  const uuids = r.out.trim().split('\n').map((s) => s.trim()).filter(Boolean);
  check('devbox uuid v4', r.rc === 0 && uuids.length === 2 && uuids.every((u) => /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(u)), uuids[0]);
  r = await run('devbox', ['devbox', '--no-color', 'uuid', '--v7']);
  check('devbox uuid v7', r.rc === 0 && /^[0-9a-f]{8}-[0-9a-f]{4}-7[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(r.out.trim()), r.out.trim());
  r = await run('devbox', ['devbox', '--no-color', 'pass', '-l', '16', '-n', '2']);
  check('devbox pass', r.rc === 0 && r.out.includes('(100 bits)') && r.out.trim().split('\n').filter((s) => s.trim()).length === 2);
  r = await run('devbox', ['devbox', 'b64', 'encode', 'hello wasm']);
  check('devbox b64 encode', r.rc === 0 && r.out.trim() === 'aGVsbG8gd2FzbQ==', r.out.trim());
  r = await run('devbox', ['devbox', 'b64', 'decode', 'aGVsbG8gd2FzbQ==']);
  check('devbox b64 decode', r.rc === 0 && r.out.trim() === 'hello wasm', r.out.trim());
  r = await run('devbox', ['devbox', 'hash', 'hello wasm']);
  check('devbox hash', r.rc === 0 && r.out.trim() === '0xf348081912ef674a', r.out.trim());
  r = await run('devbox', ['devbox', 'stats', '/in.txt'], { files: { '/in.txt': 'alpha beta\ngamma\n' } });
  check('devbox stats file', r.rc === 0 && r.out.includes('bytes: 17') && r.out.includes('words: 3') && r.out.includes('lines: 2'), r.out.trim().split('\n').pop());
  r = await run('devbox', ['devbox', '--test']);
  check('devbox self-test', r.rc === 0 && r.out.includes('PASS devbox'), r.out.trim());

  r = await run('sysbench', ['sysbench', '--help']);
  check('sysbench help', r.rc === 0 && r.out.includes('Usage: sysbench'));
  r = await run('sysbench', ['sysbench', '--quick', '--json']);
  let bench = null;
  try { bench = JSON.parse(r.out.trim()); } catch (err) {}
  check('sysbench quick json', r.rc === 0 && !!bench && bench.mode === 'quick' && bench.results.length === 4 &&
    bench.results.every((x) => x.elapsed_ms > 0 && x.rate > 0 && x.unit.length > 0),
    bench ? bench.results.map((x) => `${x.name}:${x.elapsed_ms}ms`).join(', ') : r.out.trim().slice(0, 80));
  r = await run('sysbench', ['sysbench', '--quick', '--no-color']);
  check('sysbench quick text report', r.rc === 0 && r.out.includes('Prime Sieve (200K)') && r.out.includes('Total elapsed:') && r.out.includes('\u2588'),
    r.out.split('\n').find((l) => l.includes('Total elapsed')) || '');
  r = await run('sysbench', ['sysbench', '--test']);
  check('sysbench self-test', r.rc === 0 && r.out.includes('PASS sysbench'), r.out.trim());

  r = await run('sysmon', ['sysmon', '--once']);
  check('sysmon --once', r.rc === 0 && r.out.includes('HEAVEN SYSMON') && r.out.includes('wasm-sandbox') &&
    r.out.includes('Wasm Virtual CPU') && r.out.includes('Top Processes:') && r.out.includes('wasm-compiler'),
    r.out.split('\n')[0]);
  r = await run('sysmon', ['sysmon', '--ansi-dump']);
  check('sysmon --ansi-dump frame', r.rc === 0 && r.out.includes('\x1b[1;1H') && r.out.includes('HEAVEN SYSMON') &&
    r.out.includes('\u2500') && r.out.includes('38;2;'), `bytes=${r.out.length}`);
  r = await run('sysmon', ['sysmon', '--test']);
  check('sysmon self-test', r.rc === 0 && r.out.includes('PASS sysmon'), r.out.trim());
  r = await run('sysmon', ['sysmon']);
  check('sysmon no-tty message', r.rc === 1 && r.err.includes('requires an interactive terminal'), r.err.trim());

  await testSysmonTui();
}

async function testSysmonTui() {
  const e = await instantiate('sysmon');
  for (const sym of ['cp_tui_open', 'cp_tui_frame', 'cp_tui_key', 'cp_tui_close'])
    if (typeof e[sym] !== 'function') { check(`sysmon exports ${sym}`, false); return; }
  const mem = () => new Uint8Array(e.memory.buffer);
  const frame = () => {
    e.shim_out_clear();
    const n = e.cp_tui_frame(0);
    return dec.decode(mem().slice(e.shim_out_ptr(), e.shim_out_ptr() + e.shim_out_len()));
  };
  check('sysmon tui open', e.cp_tui_open(80, 24) === 1);
  const f0 = frame();
  check('sysmon tui frame is full-screen ANSI', f0.includes('\x1b[1;1H') && f0.includes('HEAVEN SYSMON') && f0.includes('wasm-sandbox'),
    `bytes=${f0.length}`);
  e.cp_tui_key('c'.charCodeAt(0));       // sort by CPU
  const f1 = frame();
  check('sysmon tui key changes the frame', f1.length > 0 && f1 !== f0, `bytes=${f1.length}`);
  e.cp_tui_key('t'.charCodeAt(0));       // switch theme
  const f2 = frame();
  check('sysmon tui theme toggle', f2 !== f1 && f2.includes('HEAVEN SYSMON'));
  check('sysmon tui key quit', e.cp_tui_key('q'.charCodeAt(0)) === 0);
  e.cp_tui_close();
}

async function testTicTacToe() {
  const e = await instantiate('tic-tac-toe');
  for (const sym of ['cp_init', 'cp_reset', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash', 'cp_pointer', 'cp_state', 'cp_difficulty'])
    if (typeof e[sym] !== 'function') { check(`tic-tac-toe exports ${sym}`, false); return; }
  const n = e.cp_init();
  const w = e.cp_w(), h = e.cp_h();
  check('tic-tac-toe init', n === w * h && w === 920 && h === 660, `${w}x${h}`);
  const h0 = e.cp_hash() >>> 0;
  // click the centre cell (cell 4): cx = 328 + 180 + 90 = 598, cy = 68 + 180 + 90 = 248
  e.cp_pointer(598, 248, 1);
  e.cp_frame(1 / 60, 0, 0);
  const h1 = e.cp_hash() >>> 0;
  check('tic-tac-toe click places X and animates', h0 !== h1 && e.cp_state() === 0, `hash ${h0.toString(16)} -> ${h1.toString(16)}`);
  // Impossible difficulty button: x=142, y=292 + 2*46 + 19 = 403
  e.cp_pointer(142, 403, 1);
  check('tic-tac-toe difficulty selector', e.cp_difficulty() === 2, `difficulty=${e.cp_difficulty()}`);
  e.cp_pointer(598, 248, 1);
  for (let i = 0; i < 80; i++) e.cp_frame(1 / 60, 0, 0);
  // keyboard cursor (starts at 4 after reset, now taken) + arrows: move left and place
  e.cp_frame(1 / 60, 0, 1 << 2);
  e.cp_frame(1 / 60, 0, 1 << 23);
  for (let i = 0; i < 60; i++) e.cp_frame(1 / 60, 0, 0);
  const h2 = e.cp_hash() >>> 0;
  // new game via keyboard R
  e.cp_frame(1 / 60, 0, 1 << 12);
  check('tic-tac-toe R resets round', e.cp_state() === 0 && e.cp_difficulty() === 2, `state=${e.cp_state()} diff=${e.cp_difficulty()}`);
  const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  const colors = new Set();
  let alphaOk = true;
  for (let i = 0; i < fb.length; i += 4 * 101) {
    colors.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
    if (fb[i + 3] !== 255) alphaOk = false;
  }
  check('tic-tac-toe renders', colors.size >= 24 && alphaOk, `distinct=${colors.size}`);
  let sounds = 0;
  const h3 = e.cp_hash() >>> 0;
  for (let i = 0; i < 40; i++) { e.cp_frame(1 / 60, 0, 0); if (e.cp_sound()) sounds++; }
  check('tic-tac-toe animates', h2 !== h3, `hash ${h2.toString(16)} -> ${e.cp_hash() >>> 0}`);
}


async function testCgimp() {
  const e = await instantiate('cgimp');
  const required = ['cp_init', 'cp_load_rgba', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash',
    'cp_set_paint', 'cp_begin_stroke', 'cp_stroke_to', 'cp_end_stroke',
    'cp_rect_select', 'cp_select_none', 'cp_lasso_begin', 'cp_lasso_add', 'cp_lasso_commit',
    'cp_selection_active', 'cp_selection_count', 'cp_sel_ptr',
    'cp_fill_at', 'cp_fill_selection', 'cp_apply_filter', 'cp_crop',
    'cp_add_layer', 'cp_layer_count', 'cp_layer_name', 'cp_undo', 'cp_redo', 'cp_can_undo', 'cp_can_redo'];
  for (const sym of required)
    if (typeof e[sym] !== 'function') { check(`cgimp exports ${sym}`, false); return; }
  const hash = () => e.cp_hash() >>> 0;
  const pixels = () => {
    const w = e.cp_w(), h = e.cp_h();
    return new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
  };
  check('cgimp init', e.cp_init() === 1 && e.cp_w() === 640 && e.cp_h() === 420, `${e.cp_w()}x${e.cp_h()}`);

  // load an RGBA image buffer through cp_alloc / cp_load_rgba
  const w0 = 64, h0 = 48;
  const ptr = e.cp_alloc(w0 * h0 * 4);
  const buf = new Uint8Array(e.memory.buffer, ptr, w0 * h0 * 4);
  for (let y = 0; y < h0; y++) for (let x = 0; x < w0; x++) {
    const i = (y * w0 + x) * 4;
    buf[i] = 40 + x * 3; buf[i + 1] = 80 + y * 3; buf[i + 2] = 160; buf[i + 3] = 255;
  }
  check('cgimp load_rgba', e.cp_load_rgba(ptr, w0, h0) === 1 && e.cp_w() === w0 && e.cp_h() === h0, `${e.cp_w()}x${e.cp_h()}`);
  e.cp_free(ptr);

  // brush stroke changes pixels under the stroke
  e.cp_set_paint(8, 1, 0, 255, 0, 0, 255);
  const h1 = hash();
  const before = pixels().slice((10 * w0 + 10) * 4, (10 * w0 + 10) * 4 + 4);
  e.cp_begin_stroke(10, 10); e.cp_stroke_to(30, 18); e.cp_end_stroke();
  const after = pixels().slice((10 * w0 + 10) * 4, (10 * w0 + 10) * 4 + 4);
  check('cgimp brush stroke edits pixels', hash() !== h1 && after[0] === 255 && after[1] < 40 && before[0] < 255,
    `px ${before[0]},${before[1]},${before[2]} -> ${after[0]},${after[1]},${after[2]}`);
  check('cgimp undo available', e.cp_can_undo() === 1 && !e.cp_can_redo());

  // pencil is hard-edged
  e.cp_set_paint(1, 0, 0, 0, 255, 0, 255);
  const h2 = hash();
  e.cp_begin_stroke(5, 40); e.cp_stroke_to(40, 40); e.cp_end_stroke();
  check('cgimp pencil edits pixels', hash() !== h2);

  // rect selection, masked fill, clear
  const sel = e.cp_rect_select(4, 4, 20, 20);
  check('cgimp rect selection', sel === 17 * 17 && e.cp_selection_active() === 1 && e.cp_sel_ptr() > 0, `count=${sel}`);
  const h3 = hash();
  e.cp_set_color(0, 0, 255, 255);
  const filled = e.cp_fill_selection();
  check('cgimp fill selection', filled === 17 * 17 && hash() !== h3, `filled=${filled}`);

  // lasso selection
  const lasso = (function () {
    e.cp_select_none();
    e.cp_lasso_begin();
    e.cp_lasso_add(30, 5); e.cp_lasso_add(55, 5); e.cp_lasso_add(55, 35);
    const n = e.cp_lasso_commit();
    check('cgimp lasso selection', n > 100 && e.cp_selection_count() === n, `count=${n}`);
    return n;
  })();
  check('cgimp lasso committed pixels', lasso > 100);
  e.cp_select_none();
  check('cgimp deselect', e.cp_selection_active() === 0 && e.cp_selection_count() === 0);

  // flood fill
  e.cp_select_none();
  e.cp_set_color(255, 255, 0, 255);
  const h4 = hash();
  const flood = e.cp_fill_at(2, 2);
  check('cgimp flood fill', flood > 0 && hash() !== h4, `painted=${flood}`);

  // filters: CG_FX_BLUR 0, SHARPEN 1, LEVELS 2, THRESHOLD 3, GRAYSCALE 4,
  // INVERT 5, BRIGHTNESS 6, CONTRAST 7 (see cgimp_doc.hp).
  const fxList = [
    ['blur', 0, 2.5], ['sharpen', 1, 1.0], ['grayscale', 4, 0], ['invert', 5, 0],
    ['brightness', 6, 0.1], ['contrast', 7, 0.2], ['threshold', 3, 128]
  ];
  for (const [name, which, arg] of fxList) {
    const before = hash();
    const ok = e.cp_apply_filter(which, arg, 0, 0);
    check(`cgimp filter ${name}`, ok === 1 && hash() !== before);
  }

  // layers: add, paint on new layer, toggle composite, merge
  const layersBefore = e.cp_layer_count();
  const at = e.cp_add_layer();
  check('cgimp add layer', at === layersBefore && e.cp_layer_count() === layersBefore + 1, `layers=${e.cp_layer_count()}`);
  const lnamePtr = e.cp_layer_name(e.cp_active_layer());
  let lnameEnd = lnamePtr;
  while (new Uint8Array(e.memory.buffer)[lnameEnd]) lnameEnd++;
  const lname = dec.decode(new Uint8Array(e.memory.buffer).slice(lnamePtr, lnameEnd));
  check('cgimp layer name', lname.length > 0, lname);
  e.cp_set_paint(6, 1, 0, 255, 0, 255, 255);
  const h5 = hash();
  e.cp_begin_stroke(15, 15); e.cp_stroke_to(45, 30); e.cp_end_stroke();
  check('cgimp paints on new layer', hash() !== h5);

  // undo / redo restores exact pixels
  const hAfterStroke = hash();
  check('cgimp undo stroke', e.cp_undo() === 1 && hash() === h5 && e.cp_can_redo() === 1);
  check('cgimp redo stroke', e.cp_redo() === 1 && hash() === hAfterStroke);

  // crop changes document dimensions and preserves a subset of pixels
  check('cgimp crop', e.cp_crop(4, 4, 32, 24) === 1 && e.cp_w() === 32 && e.cp_h() === 24, `${e.cp_w()}x${e.cp_h()}`);
  check('cgimp undo crop', e.cp_undo() === 1 && e.cp_w() === w0 && e.cp_h() === h0, `${e.cp_w()}x${e.cp_h()}`);

  // export pixels: the composite framebuffer is fully opaque for this opaque doc
  const fb = pixels();
  let opaque = true;
  for (let i = 3; i < fb.length; i += 4) if (fb[i] !== 255) opaque = false;
  check('cgimp composite RGBA output', opaque && fb.length === w0 * h0 * 4);
}


async function testCody() {
  const e = await instantiate('cody');
  const required = ['cp_init', 'cp_alloc', 'cp_free', 'cp_doc_count', 'cp_open_doc', 'cp_close_doc',
    'cp_doc_len', 'cp_text_ptr', 'cp_insert', 'cp_delete', 'cp_undo', 'cp_redo', 'cp_can_undo', 'cp_can_redo',
    'cp_line_count', 'cp_line_of', 'cp_line_start', 'cp_line_end', 'cp_goto', 'cp_line_text', 'cp_render',
    'cp_find', 'cp_count', 'cp_replace', 'cp_lineop', 'cp_indent', 'cp_bracket', 'cp_stats', 'cp_lang',
    'cp_lang_name', 'cp_detect_lang'];
  for (const sym of required)
    if (typeof e[sym] !== 'function') { check(`cody exports ${sym}`, false); return; }
  const put = (str) => {
    const b = enc.encode(str);
    const p = e.cp_alloc(b.length + 1);
    new Uint8Array(e.memory.buffer, p, b.length).set(b);
    new Uint8Array(e.memory.buffer, p + b.length, 1)[0] = 0;
    return p;
  };
  const text = (idx) => dec.decode(new Uint8Array(e.memory.buffer, e.cp_text_ptr(idx), e.cp_doc_len(idx)));
  const cstr = (ptr) => {
    const mem = new Uint8Array(e.memory.buffer);
    let end = ptr;
    while (mem[end]) end++;
    return dec.decode(mem.slice(ptr, end));
  };

  e.cp_init();
  check('cody init', e.cp_doc_count() === 0);
  const src = fs.readFileSync(path.join(root, 'apps', 'cody', 'samples', 'hello.cp'), 'utf8');
  const srcLen = Buffer.byteLength(src, 'utf8');
  const tp = put(src), pp = put('/samples/hello.cp');
  const idx = e.cp_open_doc(pp, tp, srcLen);
  e.cp_free(tp); e.cp_free(pp);
  check('cody opens a document', idx === 0 && e.cp_doc_len(0) === srcLen && cstr(e.cp_lang_name(e.cp_lang(0))) === 'C/C++', `${e.cp_doc_len(0)} bytes`);

  const ins = put('/* wasm */\n');
  const insLen = 11;
  check('cody insert', e.cp_insert(0, 0, ins, insLen) === 1 && e.cp_doc_len(0) === srcLen + insLen);
  check('cody text round trip', text(0).startsWith('/* wasm */\nint main') || text(0).startsWith('/* wasm */\n/* hello'), text(0).slice(0, 24));
  check('cody undo/redo', e.cp_undo(0) === 1 && e.cp_doc_len(0) === srcLen && e.cp_redo(0) === 1 && e.cp_doc_len(0) === srcLen + insLen);
  e.cp_free(ins);
  check('cody delete', e.cp_delete(0, 0, insLen) === 1 && e.cp_doc_len(0) === srcLen);

  // render: highlighted rows come back as a text grid + one style byte per cell
  const rows = 8, cols = 40;
  const tb = e.cp_alloc(rows * cols), sb = e.cp_alloc(rows * cols);
  const n = e.cp_render(0, 0, rows, cols, tb, sb);
  const grid = new Uint8Array(e.memory.buffer, tb, rows * cols);
  const style = new Uint8Array(e.memory.buffer, sb, rows * cols);
  const firstRow = dec.decode(grid.slice(0, cols));
  let styled = 0, comments = 0;
  for (let i = 0; i < rows * cols; i++) { if (style[i]) styled++; if (style[i] === 3) comments++; }
  check('cody render returns rows', n === rows && firstRow.startsWith('/* hello.cp'), firstRow.trim().slice(0, 30));
  check('cody render carries highlight styles', styled > 20 && comments > 5, `styled=${styled} comment=${comments}`);
  e.cp_free(tb); e.cp_free(sb);

  // find / count / replace (literal + regex)
  const q = put('int'), out = e.cp_alloc(20);
  const count = e.cp_count(0, q, 1);
  const found = e.cp_find(0, q, 0, 1, out);
  const fr = new Int32Array(e.memory.buffer, out, 5);
  check('cody find', found === 1 && fr[4] === 1 && fr[0] > 0 && fr[1] === 3 && fr[3] === count, `count=${count} at ${fr[0]}`);
  const pos0 = fr[0];
  check('cody find next moves forward', e.cp_find(0, q, pos0 + 1, 1, out) === 1 && new Int32Array(e.memory.buffer, out, 5)[0] > pos0);
  const rq = put('[0-9]+');
  check('cody regex count', e.cp_count(0, rq, 3) >= 5, `n=${e.cp_count(0, rq, 3)}`);
  e.cp_free(q); e.cp_free(rq);

  // line operations: comment line 1 and back
  const lo = e.cp_line_start(0, 0), hi = e.cp_line_end(0, 0);
  check('cody line op comment', e.cp_lineop(0, 4, lo, hi, 4, out) === 1 && text(0).startsWith('// /* hello.cp'), text(0).slice(0, 20));
  check('cody line op uncomment', e.cp_lineop(0, 4, lo, hi, 4, out) === 1 && text(0).startsWith('/* hello.cp'), text(0).slice(0, 20));
  e.cp_free(out);

  // indent detection + bracket matching
  const ind = e.cp_alloc(16);
  check('cody indent detection', e.cp_indent(0, ind) === 1 && new Int32Array(e.memory.buffer, ind, 2)[0] === 0 && new Int32Array(e.memory.buffer, ind, 2)[1] === 4);
  const np = e.cp_alloc(16);
  const s = text(0);
  const at = Buffer.byteLength(s.slice(0, s.indexOf('main(void) {')), 'utf8') + 'main(void) '.length;
  check('cody bracket matching', e.cp_bracket(0, at, np) === 1 && new Int32Array(e.memory.buffer, np, 2)[1] > at, `open=${new Int32Array(e.memory.buffer, np, 2)[0]}`);
  e.cp_free(ind); e.cp_free(np);

  // stats + second document + close
  const st = e.cp_alloc(16);
  e.cp_stats(0, st);
  const stats = Array.from(new Int32Array(e.memory.buffer, st, 3));
  check('cody stats', stats[0] > 20 && stats[1] > 60 && stats[2] === e.cp_doc_len(0), stats.join('/'));
  e.cp_free(st);
  const ep = put('');
  const idx2 = e.cp_open_doc(put('/scratch.txt'), ep, 0);
  e.cp_free(ep);
  check('cody second document', idx2 === 1 && e.cp_doc_count() === 2 && e.cp_doc_len(1) === 0);
  e.cp_close_doc(1);
  check('cody close document', e.cp_doc_count() === 1 && e.cp_doc_len(0) === srcLen);
}


async function testCodeEditor() {
  const e = await instantiate('code-editor');
  const required = ['cp_init', 'cp_alloc', 'cp_free', 'cp_doc_count', 'cp_active', 'cp_select',
    'cp_new_doc', 'cp_close_doc', 'cp_doc_name', 'cp_doc_text', 'cp_doc_len', 'cp_doc_lang',
    'cp_doc_lang_name', 'cp_line_count', 'cp_insert', 'cp_erase', 'cp_replace', 'cp_undo',
    'cp_redo', 'cp_can_undo', 'cp_can_redo', 'cp_find', 'cp_find_back', 'cp_count',
    'cp_index_of', 'cp_replace_all', 'cp_line_of', 'cp_col_of', 'cp_offset_at', 'cp_render'];
  for (const sym of required)
    if (typeof e[sym] !== 'function') { check(`code-editor exports ${sym}`, false); return; }
  const mem = () => new Uint8Array(e.memory.buffer);
  const put = (str) => {
    const b = enc.encode(str);
    const p = e.cp_alloc(b.length + 1);
    mem().set(b, p);
    mem()[p + b.length] = 0;
    return { ptr: p, len: b.length };
  };
  const free = (s) => e.cp_free(s.ptr);
  const cstr = (ptr) => {
    const b = mem(); let end = ptr;
    while (end < b.length && b[end]) end++;
    return dec.decode(b.slice(ptr, end));
  };
  const text = (idx) => cstr(e.cp_doc_text(idx));
  const src = fs.readFileSync(path.join(root, 'apps', 'code-editor', 'samples', 'welcome.cp'), 'utf8');

  check('code-editor init', e.cp_init() === 1);
  const nm = put('welcome.cp');
  const srcPtr = put(src);
  const idx = e.cp_new_doc(nm.ptr, srcPtr.ptr, srcPtr.len);
  free(nm); free(srcPtr);
  check('code-editor opens a document', idx === 0 && e.cp_doc_count() === 1 && e.cp_doc_len(0) === enc.encode(src).length,
    `${e.cp_doc_len(0)} bytes`);
  check('code-editor detects the C+ language', cstr(e.cp_doc_lang(0)) === 'cplus' && cstr(e.cp_doc_lang_name(0)) === 'C+',
    cstr(e.cp_doc_lang_name(0)));

  // find / count / index from the shared TextSearch class
  const q = put('class');
  const first = e.cp_find(0, q.ptr, 0, 2);
  check('code-editor find locates the first class', first > 0 && e.cp_count(0, q.ptr, 0) === 3,
    `first=${first} count=${e.cp_count(0, q.ptr, 0)}`);
  check('code-editor match index', e.cp_index_of(0, q.ptr, first, 0) === 1);
  const back = e.cp_find_back(0, q.ptr, first, 2);
  check('code-editor backward find wraps to the last match', back > first);

  // render: rows with one highlight style per cell
  const cols = 64, rows = 40, stride = cols + 1;
  const outT = e.cp_alloc(rows * stride), outS = e.cp_alloc(rows * cols);
  const n = e.cp_render(0, 0, rows, cols, outT, outS);
  const m = mem();
  const row0 = dec.decode(m.subarray(outT, outT + cols)).replace(/ +$/, '');
  let keyword = 0, typeStyle = 0, comment = 0, plusses = 0;
  for (let r = 0; r < n; r++) {
    for (let c = 0; c < row0.length; c++) {
      const st = m[outS + r * cols + c];
      if (st === 1) keyword++;
      else if (st === 2) typeStyle++;
      else if (st === 4) comment++;
      else if (st === 0) plusses++;
    }
  }
  check('code-editor renders rows', n === rows && row0.startsWith('/* welcome.cp'),
    row0.slice(0, 24));
  check('code-editor render carries highlight styles', keyword > 20 && typeStyle > 10 && comment > 20,
    `kw=${keyword} type=${typeStyle} comment=${comment}`);

  // edits: insert coalesces typing, undo/redo, erase, replace
  const before = e.cp_doc_len(0);
  const ins = put('// wasm edit\n');
  let at = e.cp_insert(0, 0, ins.ptr, ins.len);
  check('code-editor insert moves the offset', at === ins.len && e.cp_doc_len(0) === before + ins.len);
  check('code-editor text round trip', text(0).startsWith('// wasm edit\n/* welcome.cp'), text(0).slice(0, 20));
  const one = put('x');
  e.cp_insert(0, 0, one.ptr, 1);
  e.cp_insert(0, 1, one.ptr, 1);
  check('code-editor coalesces typed characters', e.cp_can_undo(0) === 1 && e.cp_undo(0) === 0 && text(0).startsWith('// wasm edit'),
    text(0).slice(0, 12));
  check('code-editor redo restores the typed text', e.cp_redo(0) >= 0 && text(0).startsWith('xx// wasm edit'));
  e.cp_undo(0);
  e.cp_undo(0);
  check('code-editor undo removes the inserted line', e.cp_doc_len(0) === before && !text(0).startsWith('// wasm'), `${e.cp_doc_len(0)} bytes`);
  free(ins); free(one);

  // replace one + replace all go through UndoHistory
  const a = put('Task'), b = put('Job');
  const r = e.cp_replace(0, first - 8 < 0 ? 0 : e.cp_offset_at(0, 13, 0), 4, b.ptr, b.len);
  check('code-editor replace one rewrites a span', r > 0 && text(0).includes('Job'), text(0).slice(text(0).indexOf('class'), text(0).indexOf('class') + 12));
  e.cp_undo(0);
  const qa = put('the'), rb = put('THE');
  const nrep = e.cp_replace_all(0, qa.ptr, rb.ptr, 0);
  check('code-editor replace all', nrep === 5 && text(0).includes('THE editor') && !text(0).includes('the editor'), `n=${nrep}`);
  e.cp_undo(0);
  free(a); free(b); free(qa); free(rb);
  free(q);

  // line / column mapping + go to line
  check('code-editor line and column mapping', e.cp_line_of(0, first) === e.cp_line_of(0, first) &&
    e.cp_offset_at(0, 12, 0) > 0 && e.cp_col_of(0, e.cp_offset_at(0, 12, 0)) === 0);
  const lineCount = e.cp_line_count(0);
  check('code-editor line count', lineCount === src.split('\n').length, `${lineCount} lines`);

  // a second document with a different language
  const py = put('util.py');
  const pySrc = put('def f(x):\n    return x\n');
  const idx2 = e.cp_new_doc(py.ptr, pySrc.ptr, pySrc.len);
  free(py); free(pySrc);
  check('code-editor second document is Python', idx2 === 1 && e.cp_doc_count() === 2 &&
    cstr(e.cp_doc_lang(1)) === 'python' && cstr(e.cp_doc_lang_name(1)) === 'Python', cstr(e.cp_doc_lang_name(1)));
  e.cp_select(0);
  check('code-editor switches documents', e.cp_active() === 0 && e.cp_doc_len(0) === before);
  e.cp_close_doc(1);
  check('code-editor closes a document', e.cp_doc_count() === 1 && e.cp_doc_len(0) === before);
  e.cp_free(outT); e.cp_free(outS);
}


/* Goose GUI apps: the shared C+ UI toolkit (apps/common/cui.hp) rendered by
 * the wasm SDL3 shim. Drive them like the page does: pointer clicks in canvas
 * pixels, key/text events, then read cp_state() and the virtual file system. */
async function openCui(name) {
  const e = await instantiate(name);
  for (const sym of ['cp_init', 'cp_frame', 'cp_fb', 'cp_w', 'cp_h', 'cp_hash', 'cp_pointer', 'cp_key', 'cp_text', 'cp_sound', 'cp_state'])
    if (typeof e[sym] !== 'function') { check(`${name} exports ${sym}`, false); return null; }
  const mem = () => new Uint8Array(e.memory.buffer);
  const rdstr = (ptr) => {
    const b = mem(); let end = ptr;
    while (end < b.length && b[end]) end++;
    return dec.decode(b.slice(ptr, end));
  };
  const h = {
    e, rdstr,
    state() { return rdstr(e.cp_state()); },
    frame(dt = 1 / 60) { e.cp_frame(dt); },
    move(x, y) { e.cp_pointer(Math.round(x), Math.round(y), 0); },
    click(x, y) {
      e.cp_pointer(Math.round(x), Math.round(y), 0);
      e.cp_pointer(Math.round(x), Math.round(y), 1);
      e.cp_frame(1 / 60);
      e.cp_pointer(Math.round(x), Math.round(y), 2);
      e.cp_frame(1 / 60);
      e.cp_frame(1 / 60);
    },
    key(code, mods = 0) {
      e.cp_key(code, mods, 1); e.cp_frame(1 / 60);
      e.cp_key(code, mods, 0); e.cp_frame(1 / 60);
    },
    text(s) {
      const bytes = enc.encode(s);
      const p = e.shim_scratch();
      mem().set(bytes, p);
      e.cp_text(p, bytes.length);
      e.cp_frame(1 / 60);
    },
    colors() {
      const w = e.cp_w(), hh = e.cp_h();
      const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * hh * 4);
      const set = new Set();
      let alphaOk = true;
      for (let i = 0; i < fb.length; i += 4 * 97) {
        set.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
        if (fb[i + 3] !== 255) alphaOk = false;
      }
      return { count: set.size, alphaOk };
    },
  };
  return h;
}

async function testCalculatorWasm() {
  const h = await openCui('calculator');
  if (!h) return;
  const e = h.e;
  const n = e.cp_init();
  check('calculator init', n === 360 * 480 && e.cp_w() === 360 && e.cp_h() === 480, `${e.cp_w()}x${e.cp_h()}`);
  const PAD = 14, GAP = 8, IW = 332, IH = 452;
  const CARD = Math.max(92, IH * 0.24), GY = PAD + CARD + GAP, GH = IH - CARD - GAP;
  const BW = (IW - GAP * 3) / 4, BH = (GH - GAP * 4) / 5;
  const btn = (c, r) => [PAD + c * (BW + GAP) + BW / 2, GY + r * (BH + GAP) + BH / 2];
  h.click(...btn(0, 1)); // 7
  h.click(...btn(3, 3)); // +
  h.click(...btn(1, 1)); // 8
  h.click(...btn(3, 4)); // =
  check('calculator button arithmetic 7 + 8 = 15', h.state().includes('display=15') && h.state().includes('expr=7 + 8 ='), h.state());
  h.click(...btn(0, 0)); // C
  h.text('12*4'); h.key(13); // Enter
  check('calculator keyboard 12*4', h.state().includes('display=48') && h.state().includes('expr=12 * 4 ='), h.state());
  h.click(...btn(0, 0)); h.text('25.5'); h.key(8); // backspace -> 25.
  check('calculator backspace', h.state().includes('display=25.;'), h.state());
  h.text('5'); h.text('%'); // 25.5 % = 0.255
  check('calculator percent', h.state().includes('value=0.255'), h.state());
  h.click(...btn(0, 0)); h.click(...btn(2, 3)); h.click(...btn(3, 0)); h.click(...btn(0, 4)); h.click(...btn(3, 4));
  check('calculator divide by zero shows Error', h.state().includes('display=Error') && h.state().includes('error=1'), h.state());
  h.click(...btn(2, 4)); // CE
  check('calculator CE clears error', h.state().includes('display=0') && h.state().includes('error=0'), h.state());
  const c = h.colors();
  check('calculator renders', c.count >= 24 && c.alphaOk, `distinct=${c.count}`);
}

async function testPomodoroWasm() {
  const h = await openCui('pomodoro');
  if (!h) return;
  const e = h.e;
  const n = e.cp_init();
  check('pomodoro init', n === 420 * 520 && e.cp_w() === 420 && e.cp_h() === 520, `${e.cp_w()}x${e.cp_h()}`);
  check('pomodoro starts on Focus 25:00', h.state().includes('mode=DEEP FOCUS') && h.state().includes('time=25:00'), h.state());
  h.click(160.5, 32.0); // Short tab
  check('pomodoro tab Short', h.state().includes('mode=SHORT BREAK') && h.state().includes('time=05:00'), h.state());
  h.click(61.5, 32.0); // Focus
  h.click(111.0, 436.0); // Start
  await new Promise((r) => setTimeout(r, 120));
  h.frame(0.016);
  const running = /running=1/.test(h.state()) && /remaining=14[0-9][0-9]\./.test(h.state());
  check('pomodoro start ticks', running, h.state());
  h.click(111.0, 436.0); // Pause
  check('pomodoro pause', h.state().includes('running=0'), h.state());
  h.click(309.0, 436.0); // Reset
  check('pomodoro reset', h.state().includes('remaining=1500.000'), h.state());
  h.click(111.0, 487.0); // +1 Min
  check('pomodoro +1 Min', h.state().includes('remaining=1560.000'), h.state());
  h.click(309.0, 487.0); // Next Mode
  check('pomodoro Next Mode', h.state().includes('mode=SHORT BREAK'), h.state());
  h.key(32); // Space toggles running
  check('pomodoro space start', h.state().includes('running=1'), h.state());
  const c = h.colors();
  check('pomodoro renders', c.count >= 24 && c.alphaOk, `distinct=${c.count}`);
}

async function testEJournalWasm() {
  const h = await openCui('e-journal');
  if (!h) return;
  const e = h.e;
  const n = e.cp_init();
  check('e-journal init', n === 1020 * 660 && e.cp_w() === 1020 && e.cp_h() === 660, `${e.cp_w()}x${e.cp_h()}`);
  check('e-journal seeds demo entries', h.state().includes('entries=4') && h.state().includes('theme=warm'), h.state());
  const WIN_W = 996, RATIOS = [0.18, 0.095, 0.095, 0.075, 0.085, 0.085, 0.085, 0.095, 0.205];
  const topx = (i) => 12 + RATIOS.slice(0, i).reduce((a, b) => a + b, 0) * WIN_W;
  const topc = (i, shrink = true) => [topx(i) + (RATIOS[i] * WIN_W - (shrink ? 8 : 0)) / 2, 27];
  h.click(...topc(2)); // Settings
  check('e-journal opens settings', h.state().includes('view=settings'), h.state());
  h.click(...topc(1)); // Journal
  // The journal's tag/entry layout: click the second entry list row.
  const SX = 12 + 10, SW = (WIN_W - 8) * 0.35 - 20;
  const PANE_Y = 52;
  const ENTRY_TOP = PANE_Y + 10 + 22 + 30 + 8 + 2 * (26 + 8) + 2 + 20;
  h.click(SX + SW / 2, ENTRY_TOP + 1 * (42 + 8) + 21);
  check('e-journal selects another entry', h.state().includes('selected=3'), h.state());
  h.click(...topc(8, false)); // + New Entry
  check('e-journal new draft', h.state().includes('selected=-1'), h.state());
  const RIGHT_X = 12 + ((WIN_W - 8) * 0.35) + 8;
  const RIGHT_W = (WIN_W - 8) - ((WIN_W - 8) * 0.35);
  const EX = RIGHT_X + 10, EW = RIGHT_W - 20, EY0 = PANE_Y + 10;
  h.click(EX + EW * 0.12 + (EW * 0.88) / 2, EY0 + 16); // title field
  h.text('Smoke Entry');
  h.click(EX + EW * 0.12 + (EW * 0.88) / 2, EY0 + 32 + 8 + 15); // tags
  h.text('smoke, test');
  const BODY_Y = EY0 + 32 + 8 + 30 + 8 + 22 + 8;
  const BODY_H = (PANE_Y + (660 - 20 - (PANE_Y - 10)) - 24 - 8 - 6 - 10) - 34 - 8 - BODY_Y;
  h.click(EX + EW / 2, BODY_Y + BODY_H / 2);
  h.text('First line');
  h.key(13); // Enter inserts a newline in the multiline body
  h.text('Second line');
  const ACTION_Y = PANE_Y + (660 - 20 - (PANE_Y - 10)) - 24 - 8 - 6 - 10 - 34 + 17;
  const ACT_W = (EW - 3 * 8) / 4;
  h.click(EX + ACT_W / 2, ACTION_Y); // Save
  check('e-journal saves new entry', h.state().includes('entries=5') && h.state().includes('dirty=0'), h.state());
  // the database JSON is in the virtual FS: read it back and reload into a new instance
  const dbPathPtr = e.cp_db_path();
  const dbPath = h.rdstr(dbPathPtr);
  const pathBytes = enc.encode(dbPath + '\0');
  const sp = e.shim_scratch();
  new Uint8Array(e.memory.buffer).set(pathBytes, sp);
  const dp = e.shim_vfs_ptr(sp), dlen = e.shim_vfs_len(sp);
  check('e-journal writes the JSON database', dp > 0 && dlen > 200, `${dbPath} ${dlen} bytes`);
  const dbText = dp > 0 ? new Uint8Array(e.memory.buffer, dp, dlen).slice() : new Uint8Array(0);

  const h2 = await openCui('e-journal');
  if (h2) {
    const e2 = h2.e;
    const p2 = enc.encode(dbPath + '\0');
    const sp2 = e2.shim_scratch();
    new Uint8Array(e2.memory.buffer).set(p2, sp2);
    const dataPtr = sp2 + p2.length + 1;
    new Uint8Array(e2.memory.buffer).set(dbText, dataPtr);
    e2.shim_vfs_put(sp2, dataPtr, dbText.length);
    e2.cp_init();
    check('e-journal reloads the saved database', h2.state().includes('entries=5'), h2.state());
    const c = h2.colors();
    check('e-journal renders', c.count >= 24 && c.alphaOk, `distinct=${c.count}`);
  }
}

async function testPixelStudioWasm() {
  const h = await openCui('pixel-studio');
  if (!h) return;
  const e = h.e;
  const n = e.cp_init();
  check('pixel-studio init', n === 980 * 640 && e.cp_w() === 980 && e.cp_h() === 640, `${e.cp_w()}x${e.cp_h()}`);
  check('pixel-studio loads the Goose sprite', h.state().includes('grid=16') && h.state().includes('painted=256') && h.state().includes('tool=brush'), h.state());
  h.click(742.2, 373.0); // crimson palette swatch
  check('pixel-studio palette select', h.state().includes('r=239') && h.state().includes('g=68') && h.state().includes('b=68'), h.state());
  h.click(96.6, 154.0); // Eraser tool
  check('pixel-studio eraser tool', h.state().includes('tool=eraser'), h.state());
  h.click(867.8, 373.0); // gold (also returns to brush)
  check('pixel-studio colour resets tool', h.state().includes('tool=brush') && h.state().includes('r=250'), h.state());
  const cell = (i, j, grid = 16) => {
    const side = Math.min(471.6, 512), c = side / grid;
    return [207.2 + (471.6 - side) * 0.5 + (i + 0.5) * c, 90.2 + (528 - side) * 0.5 + (j + 0.5) * c];
  };
  const hist0 = Number((h.state().match(/hist_pos=(\d+)/) || [])[1]);
  h.click(...cell(3, 3));
  h.click(...cell(4, 4));
  const st1 = h.state();
  check('pixel-studio painting pushes history', Number(st1.match(/hist_pos=(\d+)/)[1]) > hist0, st1);
  h.click(584.0, 27.0); // Undo
  check('pixel-studio undo', h.state().includes('Undo applied.'), h.state());
  h.click(682.0, 27.0); // Redo
  check('pixel-studio redo', h.state().includes('Redo applied.'), h.state());
  h.click(780.0, 27.0); // Clear
  check('pixel-studio clear', h.state().includes('painted=0'), h.state());
  h.click(584.0, 27.0); // Undo clear
  check('pixel-studio undo clear', h.state().includes('painted=256'), h.state());
  h.click(374.5, 27.0); // 24x24
  check('pixel-studio 24x24 canvas', h.state().includes('grid=24'), h.state());
  h.click(267.5, 27.0); // 16x16
  h.click(900.5, 27.0); // Export...
  check('pixel-studio export dialog', h.state().includes('dialog=1'), h.state());
  h.click(330.0, 288.0); // PNG 16x
  h.click(370.0, 421.0); // Save
  let pngPath = null;
  for (let i = 0; i < e.shim_vfs_count(); i++) {
    const np = e.shim_vfs_name(i);
    if (!np) continue;
    const nm = h.rdstr(np);
    if (nm.endsWith('.png')) pngPath = nm;
  }
  check('pixel-studio export writes a PNG file', !!pngPath, pngPath || 'none');
  if (pngPath) {
    const pb = enc.encode(pngPath + '\0');
    const sp = e.shim_scratch();
    new Uint8Array(e.memory.buffer).set(pb, sp);
    const ptr = e.shim_vfs_ptr(sp), len = e.shim_vfs_len(sp);
    const png = new Uint8Array(e.memory.buffer, ptr, len);
    const sig = Array.from(png.slice(0, 8)).map((x) => x.toString(16).padStart(2, '0')).join('');
    const dim = (png[16] << 24) | (png[17] << 16) | (png[18] << 8) | png[19];
    check('pixel-studio exported PNG is a 256x256 image', sig === '89504e470d0a1a0a' && dim === 256 && len > 1000, `sig=${sig} dim=${dim} len=${len}`);
  }
  const c = h.colors();
  check('pixel-studio renders', c.count >= 24 && c.alphaOk, `distinct=${c.count}`);
}

console.log('games:');
for (const g of GAMES) await (g === 'tic-tac-toe' ? testTicTacToe() : testGame(g));
console.log('doom:');
await testDoom();
console.log('formula 3D:');
await testFormula3D();
console.log('neon-breakout:');
await testNeonBreakout();
console.log('sky-dash:');
await testSkyDash();
console.log('super-goose:');
await testSuperGoose();
console.log('voxel-runner:');
await testVoxelRunner();
console.log('apps:');
await testApps();
console.log('cgimp editor:');
await testCgimp();
console.log('cody editor:');
await testCody();
console.log('code-editor (GTK4 editor core):');
await testCodeEditor();
console.log('cui apps:');
await testCalculatorWasm();
await testPomodoroWasm();
await testEJournalWasm();
await testPixelStudioWasm();
if (failures) { console.log(`\n${failures} check(s) failed`); process.exit(1); }
console.log('\nall wasm smoke checks passed');
