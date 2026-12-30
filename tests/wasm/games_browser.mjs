/*
 * games_browser.mjs — load the four awesome-goose game pages (?app=<id>) in
 * headless Chrome over the DevTools protocol (no npm packages) to prove the
 * wasm modules boot in a real browser, draw a non-blank canvas, advance their
 * frames and receive keyboard input through window.CPGame.
 *
 *   node tests/wasm/games_browser.mjs [path-to-repo-root]
 *
 * Skips (exit 0 with a SKIP line) when Chrome/Chromium is not installed.
 */
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = process.argv[2] || path.resolve(here, '..', '..');

const CHROME_CANDIDATES = [
  process.env.CHROME_PATH,
  '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  '/Applications/Chromium.app/Contents/MacOS/Chromium',
  '/usr/bin/google-chrome',
  '/usr/bin/google-chrome-stable',
  '/usr/bin/chromium',
  '/usr/bin/chromium-browser'
].filter(Boolean);
const chromePath = CHROME_CANDIDATES.find((p) => fs.existsSync(p));
if (!chromePath) {
  console.log('SKIP games browser test: no Chrome/Chromium binary found');
  process.exit(0);
}

const GAMES = [
  { id: 'neon-breakout', w: 800, h: 600, key: 'Space', bit: 1 << 8 },
  { id: 'sky-dash', w: 960, h: 540, key: 'Space', bit: 1 << 8 },
  { id: 'super-goose', w: 960, h: 540, key: 'ArrowRight', bit: 1 << 3 },
  { id: 'voxel-runner', w: 960, h: 600, key: 'ArrowLeft', bit: 1 << 2 }
];

let failures = 0;
function check(name, cond, detail) {
  console.log(`  ${cond ? 'PASS' : 'FAIL'} ${name}${detail ? ' — ' + detail : ''}`);
  if (!cond) failures++;
}

const port = 9300 + Math.floor(Math.random() * 400);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'games-cdp-'));
const chrome = spawn(chromePath, [
  '--headless=new', '--disable-gpu', '--no-sandbox', '--hide-scrollbars',
  '--disable-background-networking', '--no-first-run', '--no-default-browser-check',
  '--autoplay-policy=no-user-gesture-required',
  `--remote-debugging-port=${port}`, '--window-size=1300,1080',
  `--user-data-dir=${profile}`, 'about:blank'
], { stdio: ['ignore', 'ignore', 'pipe'] });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function waitForDevtools() {
  for (let i = 0; i < 120; i++) {
    try {
      const r = await fetch(`http://127.0.0.1:${port}/json/version`);
      if (r.ok) return;
    } catch (err) {}
    await sleep(100);
  }
  throw new Error('Chrome DevTools endpoint did not come up');
}

let ws;
try {
  await waitForDevtools();
  const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  const page = targets.find((t) => t.type === 'page');
  ws = new WebSocket(page.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => { ws.onopen = resolve; ws.onerror = reject; });
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (ev) => {
    const msg = JSON.parse(ev.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      if (msg.error) p.reject(new Error(JSON.stringify(msg.error)));
      else p.resolve(msg.result);
    }
  };
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    const id = ++seq;
    pending.set(id, { resolve, reject });
    ws.send(JSON.stringify({ id, method, params }));
  });
  const evalJs = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) {
      throw new Error('JS exception: ' + JSON.stringify(r.exceptionDetails.exception || r.exceptionDetails));
    }
    return r.result.value;
  };

  await send('Page.enable');
  await send('Runtime.enable');
  await send('Page.addScriptToEvaluateOnNewDocument', {
    source: "window.__errors = []; window.addEventListener('error', (e) => window.__errors.push(String(e.message || e.error))); window.addEventListener('unhandledrejection', (e) => window.__errors.push(String(e.reason)));"
  });
  await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 1080, deviceScaleFactor: 1, mobile: false });

  for (const g of GAMES) {
    await send('Page.navigate', { url: `file://${repo}/web/index.html?app=${g.id}` });
    let ready = false;
    for (let i = 0; i < 120; i++) {
      await sleep(150);
      ready = await evalJs(`(() => { const h = window.CPGame && window.CPGame.current(); return !!(h && h.running && h.frames > 2); })()`);
      if (ready) break;
    }
    check(`${g.id} boots in the browser`, ready);

    const info = await evalJs(`(() => {
      const h = window.CPGame.current();
      const c = document.getElementById('screen');
      const ctx = c.getContext('2d');
      const d = ctx.getImageData(0, 0, c.width, c.height).data;
      const colors = new Set();
      for (let i = 0; i < d.length; i += 4 * 97) colors.add((d[i] << 16) | (d[i + 1] << 8) | d[i + 2]);
      return { name: h.name, frames: h.frames, w: c.width, h: c.height, colors: colors.size, errors: (window.__errors || []).slice() };
    })()`);
    check(`${g.id} canvas size`, info.w === g.w && info.h === g.h, `${info.w}x${info.h}`);
    check(`${g.id} draws`, info.colors >= 12, `distinct=${info.colors}`);
    check(`${g.id} page has no script errors`, info.errors.length === 0, info.errors.join('; '));

    const before = await evalJs(`window.CPGame.current().frames`);
    await evalJs(`window.dispatchEvent(new KeyboardEvent('keydown', { code: '${g.key}', bubbles: true })); true`);
    await sleep(120);
    const after = await evalJs(`(() => { const h = window.CPGame.current(); return { frames: h.frames, held: h.held }; })()`);
    await evalJs(`window.dispatchEvent(new KeyboardEvent('keyup', { code: '${g.key}', bubbles: true })); true`);
    check(`${g.id} animates`, after.frames > before, `frames ${before} -> ${after.frames}`);
    check(`${g.id} receives keyboard input`, (after.held & g.bit) !== 0, `held=${after.held}`);
  }

  if (failures) console.log(`\n${failures} browser check(s) failed`);
  else console.log('\nall games browser checks passed');
} finally {
  try { if (ws) ws.close(); } catch (err) {}
  try { chrome.kill('SIGKILL'); } catch (err) {}
  try { fs.rmSync(profile, { recursive: true, force: true }); } catch (err) {}
}
process.exit(failures ? 1 : 0);
