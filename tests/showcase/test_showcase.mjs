/*
 * C+ showcase gallery tests.
 *
 * Run from the repository root:
 *   node tests/showcase/test_showcase.mjs
 *
 * Covers the static gallery page, the generated manifest (screenshots resolve,
 * browser entries point at a real wasm module in the player catalog or the
 * c-plus playground, native-only entries carry a reason and run command), and
 * the click handler that opens the player.
 */
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const testsDir = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(testsDir, '..', '..');
const webDir = path.join(repoRoot, 'web');
const showcaseDir = path.join(webDir, 'showcase');

const tests = [];
let passed = 0;

function test(name, fn) {
  tests.push({ name, fn });
}

function read(relativePath) {
  return fs.readFileSync(path.join(webDir, relativePath), 'utf8');
}

function loadScript(relativePath, sandbox) {
  vm.createContext(sandbox);
  vm.runInContext(read(relativePath), sandbox, { filename: relativePath });
  return sandbox;
}

function loadDemos() {
  const sandbox = { window: {}, console };
  sandbox.window.window = sandbox.window;
  loadScript('showcase/demos.js', sandbox);
  return sandbox.window.CPLUS_DEMOS;
}

function loadGalleryApp() {
  const sandbox = { window: { location: { href: '' } }, console };
  sandbox.window.window = sandbox.window;
  loadScript('showcase/demos.js', sandbox);
  loadScript('showcase/app.js', sandbox);
  return sandbox.window;
}

function playerCatalogIds() {
  const html = read('index.html');
  const ids = new Set();
  for (const match of html.matchAll(/\{\s*id:\s*'([^']+)',\s*wasm:\s*'([^']+)'/g)) {
    ids.add(match[1]);
    ids.add(match[2]);
  }
  return ids;
}

const CPLUS_PLAYGROUND = 'https://haseeb-heaven.github.io/c-plus/playground/';

// ---------- Page ----------

test('showcase page exists and wires the gallery scripts', () => {
  const html = read('showcase/index.html');
  assert.match(html, /id="gallery"/);
  assert.match(html, /id="demo-search"/);
  assert.match(html, /id="demo-filter"/);
  assert.match(html, /<script src="demos\.js"><\/script>/);
  assert.match(html, /<script src="app\.js"><\/script>/);
  assert.match(html, /rel="canonical" href="https:\/\/haseeb-heaven\.github\.io\/awesome-c-plus\/showcase\/"/);
});

test('the WASM player links to the showcase gallery and reads ?app=', () => {
  const html = read('index.html');
  assert.match(html, /href="showcase\/"/);
  assert.match(html, /new URLSearchParams\(location\.search\)\.get\('app'\)/);
});

test('manifest covers the showcase categories and every entry has its fields', () => {
  const demos = loadDemos();
  const categories = new Set(demos.map((demo) => demo.category));
  for (const required of [
    'Games 3D', 'CLI & devtools', 'Compilers & infra', 'AI agents', 'Desktop apps',
    'Games', 'Olive 2D', 'Apps', 'Graphics demos', 'SafeLibs', 'C+ STL', 'Modern C ports'
  ]) {
    assert.ok(categories.has(required), 'missing category: ' + required);
  }
  assert.ok(!categories.has('Standard library'), 'Standard library demos must stay out of the gallery');
  const ids = new Set();
  for (const demo of demos) {
    assert.equal(typeof demo.id, 'string');
    assert.ok(demo.id.length > 0);
    assert.ok(!ids.has(demo.id), 'duplicate demo id: ' + demo.id);
    ids.add(demo.id);
    assert.ok(demo.name && demo.summary, 'missing name/summary: ' + demo.id);
    assert.ok(demo.source, 'missing source: ' + demo.id);
    assert.ok(demo.run, 'missing run command: ' + demo.id);
    assert.ok(demo.mode === 'browser' || demo.mode === 'local', 'bad mode: ' + demo.id);
    assert.match(demo.sourceUrl, /^https:\/\/github\.com\/haseeb-heaven\/(awesome-c-plus|c-plus)\/blob\/develop\//);
  }
});

test('every screenshot resolves to a real PNG file', () => {
  const demos = loadDemos();
  for (const demo of demos) {
    if (!demo.screenshot) {
      continue;
    }
    const shot = path.join(showcaseDir, demo.screenshot);
    assert.ok(fs.existsSync(shot), 'missing screenshot file: ' + demo.screenshot);
    const bytes = fs.readFileSync(shot);
    assert.ok(bytes.length > 100, 'screenshot too small: ' + demo.screenshot);
    assert.equal(bytes.subarray(0, 4).toString('hex'), '89504e47', 'not a PNG: ' + demo.screenshot);
  }
});

// ---------- Browser entries ----------

test('showcase apps marked browser have a real wasm module in the player catalog', () => {
  const demos = loadDemos().filter((demo) => demo.origin !== 'c-plus' && demo.mode === 'browser');
  assert.equal(demos.length, 26, 'expected the 26 WebAssembly showcase projects');
  const wasmIds = new Set(demos.map((demo) => demo.wasm));
  for (const id of ['snake', 'maze-3d', 'retro-maze-3d', 'pacman', 'tic-tac-toe', 'doom',
    'neon-breakout', 'sky-dash', 'super-goose', 'voxel-runner', 'cgimp', 'cody',
    'code-editor', 'devbox', 'sysbench', 'sysmon', 'calculator', 'pomodoro',
    'e-journal', 'pixel-studio']) {
    assert.ok(wasmIds.has(id), 'missing browser-playable project: ' + id);
  }
  const catalogIds = playerCatalogIds();
  for (const demo of demos) {
    assert.ok(demo.wasm, 'browser project without a wasm module: ' + demo.id);
    assert.ok(catalogIds.has(demo.wasm), 'player catalog has no entry for wasm id: ' + demo.wasm);
    const modulePath = path.join(webDir, 'wasm', demo.wasm + '.wasm');
    assert.ok(fs.existsSync(modulePath), 'missing wasm module: ' + demo.wasm + '.wasm');
    const bytes = fs.readFileSync(modulePath);
    assert.ok(bytes.length > 1024, 'wasm module too small: ' + demo.wasm + '.wasm');
    assert.equal(bytes.subarray(0, 4).toString('hex'), '0061736d', 'bad wasm magic: ' + demo.wasm + '.wasm');
    assert.equal(demo.playground, undefined, demo.id + ' must not point at a c-plus playground example');
  }
});

test('every in-repo showcase project points at a real folder, README and run script', () => {
  const demos = loadDemos().filter((demo) => demo.origin !== 'c-plus');
  for (const demo of demos) {
    const dir = path.join(repoRoot, demo.source);
    assert.ok(fs.existsSync(dir), 'missing project folder: ' + demo.source);
    assert.ok(fs.existsSync(path.join(dir, 'README.md')), 'missing README: ' + demo.source);
    const cdMatch = demo.run.match(/^cd\s+(\S+)\s+&&\s+(\S+)/);
    if (cdMatch) {
      assert.ok(
        fs.existsSync(path.join(repoRoot, cdMatch[1], cdMatch[2])),
        'missing run target: ' + demo.run
      );
    }
    const openMatch = demo.run.match(/^open\s+(\S+)/);
    if (openMatch) {
      assert.ok(fs.existsSync(path.join(repoRoot, openMatch[1])), 'missing run file: ' + demo.run);
    }
  }
});

test('every native-only project is honestly marked with a reason and run command', () => {
  const demos = loadDemos();
  for (const id of [
    'catatui', 'rivet-actors', 'stillroom-backend', 'macos-computer-use',
    'cplus-anything', 'cbrowser', 'macos-launcher', 'theos-reader',
    'olive-sdl', 'olive-still', 'nuklear-gui', 'microui', 'sokol-cube'
  ]) {
    const demo = demos.find((item) => item.id === id);
    assert.ok(demo, 'missing demo: ' + id);
    assert.equal(demo.mode, 'local', id + ' must be marked native-only');
    assert.ok(demo.reason, id + ' needs an honest reason');
    assert.ok(demo.run, id + ' needs a run command');
    assert.ok(demo.screenshot, id + ' needs a screenshot');
    assert.equal(demo.wasm, undefined, id + ' must not ship a dead browser player');
    assert.equal(demo.playground, undefined, id + ' must not ship a dead Play button');
  }
});

test('every browser C+ example maps to a c-plus playground example', () => {
  const demos = loadDemos().filter((demo) => demo.origin === 'c-plus' && demo.mode === 'browser');
  assert.ok(demos.length >= 18, 'expected the browser playground set');
  for (const demo of demos) {
    assert.ok(demo.playground, 'browser demo without playground id: ' + demo.id);
    assert.equal(demo.wasm, undefined, 'c-plus example must not point at the local WASM player: ' + demo.id);
    assert.match(demo.sourceUrl, /^https:\/\/github\.com\/haseeb-heaven\/c-plus\/blob\/develop\//);
  }
});

test('formula-cplus browser entry is the 3D Formula Blood port', () => {
  const formula = loadDemos().find((demo) => demo.id === 'formula-cplus');
  assert.ok(formula, 'missing formula-cplus entry');
  assert.equal(formula.mode, 'browser');
  assert.equal(formula.wasm, 'formula');
  assert.match(formula.summary, /Formula Blood/);
  assert.match(formula.summary, /3D/);
  const html = read('index.html');
  const entry = html.match(/id:\s*'formula'[\s\S]*?keys:\s*\[[\s\S]*?\]\s*\}/);
  assert.ok(entry, 'formula player catalog entry missing');
  assert.match(entry[0], /3D Formula Blood/);
  for (const key of ['Shift', 'camera', 'Esc', 'pit', 'reset']) {
    assert.ok(entry[0].includes(key), 'formula controls missing: ' + key);
  }
});

test('formula-cplus browser steering and car depth test stay fixed', () => {
  const gameJs = read('game.js');
  const keys = fs.readFileSync(path.join(webDir, 'wasm_shim', 'game_keys.h'), 'utf8');
  const jsBit = (code) => {
    const m = gameJs.match(new RegExp('\\b' + code + ':\\s*1\\s*<<\\s*(\\d+)'));
    assert.ok(m, 'game.js has no key bit for ' + code);
    return 1 << Number(m[1]);
  };
  const cBit = (name) => {
    const m = keys.match(new RegExp('#define ' + name + '\\s+\\(1u << (\\d+)\\)'));
    assert.ok(m, 'game_keys.h has no ' + name);
    return 1 << Number(m[1]);
  };
  for (const [code, macro] of [['ArrowLeft', 'CPK_LEFT'], ['ArrowRight', 'CPK_RIGHT'], ['KeyA', 'CPK_A'], ['KeyD', 'CPK_D']]) {
    assert.equal(jsBit(code), cBit(macro), 'game.js bit for ' + code + ' must match ' + macro);
  }
  const wrapper = fs.readFileSync(path.join(repoRoot, 'games', 'formula-cplus', 'wasm', 'formula_wasm.cp'), 'utf8');
  assert.match(wrapper, /held & \(CPK_A \| CPK_LEFT\)\) steer \+= 1\.0f/, 'A/Left must steer left (+1)');
  assert.match(wrapper, /held & \(CPK_D \| CPK_RIGHT\)\) steer -= 1\.0f/, 'D/Right must steer right (-1)');
  const renderHp = fs.readFileSync(path.join(repoRoot, 'games', 'formula-cplus', 'src', 'render.hp'), 'utf8');
  assert.match(renderHp, /float z = za \+ beta \* dz1 \+ \(1\.0f - alpha - beta\) \* dz2;/, 'rasterizer depth must use the matching barycentrics');
});

test('play URL and click handler reach the player or the c-plus playground', () => {
  const win = loadGalleryApp();
  const gallery = win.CPLUSDemoGallery;
  assert.ok(gallery);
  const demos = win.CPLUS_DEMOS;
  const wasmDemo = demos.find((demo) => demo.mode === 'browser' && demo.wasm);
  assert.ok(wasmDemo);
  assert.equal(gallery.playUrl(wasmDemo), '../index.html?app=' + encodeURIComponent(wasmDemo.wasm));
  assert.equal(gallery.openInPlayground(wasmDemo), '../index.html?app=' + encodeURIComponent(wasmDemo.wasm));
  assert.equal(win.location.href, '../index.html?app=' + encodeURIComponent(wasmDemo.wasm));

  const playgroundDemo = demos.find((demo) => demo.mode === 'browser' && demo.playground);
  assert.ok(playgroundDemo);
  assert.equal(
    gallery.playUrl(playgroundDemo),
    CPLUS_PLAYGROUND + '?example=' + encodeURIComponent(playgroundDemo.playground)
  );
  assert.equal(gallery.playUrl(demos.find((demo) => demo.mode === 'local')), '');
});

test('clicking the Run button in a rendered card opens the player', () => {
  function makeNode(tag) {
    return {
      tag,
      className: '',
      textContent: '',
      children: [],
      attrs: {},
      listeners: {},
      setAttribute(name, value) { this.attrs[name] = value; },
      appendChild(child) { this.children.push(child); return child; },
      addEventListener(name, fn) { this.listeners[name] = fn; }
    };
  }
  const sandbox = {
    window: { location: { href: '' } },
    console,
    document: {
      createElement: makeNode,
      getElementById: () => null,
      addEventListener: () => {}
    }
  };
  sandbox.window.window = sandbox.window;
  loadScript('showcase/demos.js', sandbox);
  loadScript('showcase/app.js', sandbox);
  const wasmDemo = sandbox.window.CPLUS_DEMOS.find((demo) => demo.mode === 'browser' && demo.wasm);
  const root = makeNode('div');
  sandbox.window.CPLUSDemoGallery.render(root, [wasmDemo]);
  function find(node, predicate) {
    if (predicate(node)) return node;
    for (const child of node.children || []) {
      const found = find(child, predicate);
      if (found) return found;
    }
    return null;
  }
  const button = find(root, (node) => node.tag === 'button' && node.className === 'demo-play');
  assert.ok(button, 'Run button not rendered');
  assert.equal(typeof button.listeners.click, 'function');
  button.listeners.click();
  assert.equal(sandbox.window.location.href, '../index.html?app=' + encodeURIComponent(wasmDemo.wasm));
});

for (const { name, fn } of tests) {
  await fn();
  passed++;
  console.log('PASS ' + name);
}

console.log('\nshowcase gallery tests: ' + passed + ' passed, 0 failed');
