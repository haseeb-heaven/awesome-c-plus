/*
 * cui_browser.mjs — drive the Goose GUI app wasm builds in headless Chrome
 * over the DevTools protocol (no npm packages) to prove the modules load in a
 * real browser through web/index.html?app=<id>, draw to the canvas, and react
 * to real pointer/keyboard events.
 *
 *   node tests/wasm/cui_browser.mjs [path-to-repo-root]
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
  console.log('SKIP cui browser test: no Chrome/Chromium binary found');
  process.exit(0);
}

let failures = 0;
function check(name, cond, detail) {
  console.log(`  ${cond ? 'PASS' : 'FAIL'} ${name}${detail ? ' — ' + detail : ''}`);
  if (!cond) failures++;
}

const port = 9800 + Math.floor(Math.random() * 400);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'cui-cdp-'));
const chrome = spawn(chromePath, [
  '--headless=new', '--disable-gpu', '--no-sandbox', '--hide-scrollbars',
  '--disable-background-networking', '--no-first-run', '--no-default-browser-check',
  '--disable-features=Translate', '--autoplay-policy=no-user-gesture-required',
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
  const errors = [];
  ws.onmessage = (ev) => {
    const msg = JSON.parse(ev.data);
    if (msg.method === 'Runtime.exceptionThrown') {
      const d = msg.params.exceptionDetails;
      errors.push((d.exception && d.exception.description) || d.text);
    }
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
  await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 1080, deviceScaleFactor: 1, mobile: false });

  async function openApp(id, w, h) {
    await send('Page.navigate', { url: `file://${repo}/web/index.html?app=${id}` });
    for (let i = 0; i < 120; i++) {
      await sleep(150);
      const ready = await evalJs(`(() => { const h = window.CPCui && window.CPCui.current(); return !!(h && h.wasm && h.wasm.cp_w() === ${w} && h.wasm.cp_h() === ${h}); })()`);
      if (ready) return true;
    }
    return false;
  }

  // helpers installed in the page: pointer click in canvas pixel space and
  // read the module's cp_state() string / canvas pixel samples.
  const installHelpers = () => evalJs(`window.__cui = {
    st() { const e = window.CPCui.current().wasm; const p = e.cp_state(); const b = new Uint8Array(e.memory.buffer, p, 256); let s = ''; for (const c of b) { if (!c) break; s += String.fromCharCode(c); } return s; },
    pt(x, y) { const c = window.CPCui.current().canvas; const r = c.getBoundingClientRect(); return { x: r.left + x / c.width * r.width, y: r.top + y / c.height * r.height }; },
    click(x, y) {
      const c = window.CPCui.current().canvas; const p = this.pt(x, y);
      c.dispatchEvent(new PointerEvent('pointermove', { bubbles: true, clientX: p.x, clientY: p.y, button: 0, buttons: 0, pointerId: 1, pointerType: 'mouse' }));
      c.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, clientX: p.x, clientY: p.y, button: 0, buttons: 1, pointerId: 1, pointerType: 'mouse' }));
      return new Promise((res) => setTimeout(() => {
        c.dispatchEvent(new PointerEvent('pointerup', { bubbles: true, clientX: p.x, clientY: p.y, button: 0, buttons: 0, pointerId: 1, pointerType: 'mouse' }));
        setTimeout(res, 120);
      }, 60));
    },
    canvasColors() {
      const c = window.CPCui.current().canvas; const ctx = c.getContext('2d');
      const d = ctx.getImageData(0, 0, c.width, c.height).data;
      const set = new Set(); let opaque = 0;
      for (let i = 0; i < d.length; i += 4 * 97) { set.add((d[i] << 16) | (d[i + 1] << 8) | d[i + 2]); if (d[i + 3] === 255) opaque++; }
      return { colors: set.size, opaque };
    }
  }; true`);

  // ---- calculator ----
  check('browser loads calculator', await openApp('calculator', 360, 480));
  await installHelpers();
  await sleep(150);
  const calcColors = await evalJs(`window.__cui.canvasColors()`);
  check('calculator canvas is drawn', calcColors.colors >= 12 && calcColors.opaque > 10, `colors=${calcColors.colors}`);
  const PAD = 14, GAP = 8, IW = 332, IH = 452;
  const CARD = Math.max(92, IH * 0.24), GY = PAD + CARD + GAP, GH = IH - CARD - GAP;
  const BW = (IW - GAP * 3) / 4, BH = (GH - GAP * 4) / 5;
  const btn = (c, r) => [PAD + c * (BW + GAP) + BW / 2, GY + r * (BH + GAP) + BH / 2];
  for (const pos of [btn(0, 1), btn(3, 3), btn(1, 1), btn(3, 4)]) {
    const p = pos;
    await evalJs(`window.__cui.click(${p[0]}, ${p[1]})`);
  }
  const calcState = await evalJs(`window.__cui.st()`);
  check('calculator mouse clicks compute 7 + 8 = 15', calcState.includes('display=15'), calcState);

  // ---- pomodoro ----
  check('browser loads pomodoro', await openApp('pomodoro', 420, 520));
  await installHelpers();
  await sleep(150);
  const pomColors = await evalJs(`window.__cui.canvasColors()`);
  check('pomodoro canvas is drawn', pomColors.colors >= 12 && pomColors.opaque > 10, `colors=${pomColors.colors}`);
  await evalJs(`window.__cui.click(160.5, 32.0)`);
  const pomState = await evalJs(`window.__cui.st()`);
  check('pomodoro mouse click switches to Short Break', pomState.includes('mode=SHORT BREAK'), pomState);

  // ---- e-journal ----
  check('browser loads e-journal', await openApp('e-journal', 1020, 660));
  await installHelpers();
  await sleep(200);
  const journalColors = await evalJs(`window.__cui.canvasColors()`);
  check('e-journal canvas is drawn', journalColors.colors >= 12 && journalColors.opaque > 10, `colors=${journalColors.colors}`);
  const journalState = await evalJs(`window.__cui.st()`);
  check('e-journal shows the seeded entries', journalState.includes('entries=4'), journalState);

  // ---- pixel-studio ----
  check('browser loads pixel-studio', await openApp('pixel-studio', 980, 640));
  await installHelpers();
  await sleep(200);
  const studioColors = await evalJs(`window.__cui.canvasColors()`);
  check('pixel-studio canvas is drawn', studioColors.colors >= 12 && studioColors.opaque > 10, `colors=${studioColors.colors}`);
  await evalJs(`window.__cui.click(742.2, 373.0)`);
  const studioState = await evalJs(`window.__cui.st()`);
  check('pixel-studio palette click selects crimson', studioState.includes('r=239') && studioState.includes('g=68'), studioState);

  check('no uncaught page exceptions', errors.length === 0, errors.join(' | '));
  if (!failures) console.log('all cui browser checks passed');
} finally {
  try { if (ws) ws.close(); } catch (err) {}
  try { chrome.kill('SIGKILL'); } catch (err) {}
  try { fs.rmSync(profile, { recursive: true, force: true }); } catch (err) {}
}
if (failures) { console.log(`\n${failures} check(s) failed`); process.exit(1); }
