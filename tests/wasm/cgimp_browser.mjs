/*
 * cgimp_browser.mjs — drive the cgimp browser editor in headless Chrome over
 * the DevTools protocol (no npm packages) to prove the wasm build loads in a
 * real browser and that UI interactions change pixels.
 *
 *   node tests/wasm/cgimp_browser.mjs [path-to-repo-root]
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
  console.log('SKIP cgimp browser test: no Chrome/Chromium binary found');
  process.exit(0);
}

let failures = 0;
function check(name, cond, detail) {
  console.log(`  ${cond ? 'PASS' : 'FAIL'} ${name}${detail ? ' — ' + detail : ''}`);
  if (!cond) failures++;
}

const port = 9300 + Math.floor(Math.random() * 400);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'cgimp-cdp-'));
const chrome = spawn(chromePath, [
  '--headless=new', '--disable-gpu', '--no-sandbox', '--hide-scrollbars',
  '--disable-background-networking', '--no-first-run', '--no-default-browser-check',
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
  await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 1080, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `file://${repo}/web/index.html?app=cgimp` });

  let ready = false;
  for (let i = 0; i < 120; i++) {
    await sleep(150);
    ready = await evalJs(`(() => { const h = window.CPGimp && window.CPGimp.current(); return !!(h && h.wasm && h.wasm.cp_w() === 960); })()`);
    if (ready) break;
  }
  check('browser loads cgimp.wasm and the bundled sample', ready);

  await evalJs(`window.__cgHelpers = {
    pt(nx, ny) { const c = window.CPGimp.current().canvas; const r = c.getBoundingClientRect(); return { x: r.left + nx * r.width, y: r.top + ny * r.height }; },
    drag(x0, y0, x1, y1, n) {
      n = n || 10; const c = window.CPGimp.current().canvas;
      for (let i = 0; i <= n; i++) {
        const t = i / n; const p = this.pt(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t);
        const type = i === 0 ? 'pointerdown' : (i === n ? 'pointerup' : 'pointermove');
        c.dispatchEvent(new PointerEvent(type, { bubbles: true, clientX: p.x, clientY: p.y, button: 0, buttons: i === n ? 0 : 1, pointerId: 1, pointerType: 'mouse' }));
      }
    },
    btn(label) { [...document.querySelectorAll('.cgimp-btn')].find((b) => b.textContent.trim() === label).click(); },
    fx(label) { [...document.querySelectorAll('.cgimp-filters .cgimp-btn')].find((b) => b.textContent.trim() === label).click(); },
    swatch(hex) { document.querySelector('.cgimp-swatch[title="' + hex + '"]').click(); }
  }; true`);

  const hash = () => evalJs(`window.CPGimp.current().wasm.cp_hash() >>> 0`);
  const pixelAt = (nx, ny) => evalJs(`(() => { const e = window.CPGimp.current().wasm; const w = e.cp_w(), h = e.cp_h(); const x = Math.floor(${nx} * w), y = Math.floor(${ny} * h); const fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4); const i = (y * w + x) * 4; return [fb[i], fb[i + 1], fb[i + 2], fb[i + 3]]; })()`);

  // brush stroke with the red swatch
  const h0 = await hash();
  const p0 = await pixelAt(0.30, 0.33);
  await evalJs(`window.__cgHelpers.btn('Brush'); window.__cgHelpers.swatch('#ff5c5c'); window.__cgHelpers.drag(0.18, 0.30, 0.42, 0.36, 14); true`);
  await sleep(100);
  const h1 = await hash();
  const p1 = await pixelAt(0.30, 0.33);
  check('brush stroke changes pixels', h0 !== h1 && p0.join(',') !== p1.join(','), `px ${p0.join(',')} -> ${p1.join(',')}`);

  // rect selection + fill selection
  await evalJs(`window.__cgHelpers.btn('Rect'); window.__cgHelpers.drag(0.58, 0.58, 0.78, 0.80, 8); true`);
  await sleep(80);
  const sel = await evalJs(`window.CPGimp.current().wasm.cp_selection_count()`);
  check('rect selection selects pixels', sel > 5000, `count=${sel}`);
  const h2 = await hash();
  await evalJs(`window.__cgHelpers.swatch('#33d6e0'); window.__cgHelpers.btn('Fill Sel'); true`);
  await sleep(120);
  check('fill selection changes pixels', (await hash()) !== h2);

  // lasso selection
  await evalJs(`window.__cgHelpers.btn('None'); window.__cgHelpers.btn('Lasso'); true`);
  await evalJs(`(() => { const pts = []; for (let i = 0; i <= 24; i++) { const a = Math.PI * 2 * i / 24; pts.push([0.70 + 0.10 * Math.cos(a), 0.33 + 0.12 * Math.sin(a)]); } const c = window.CPGimp.current().canvas; for (let i = 0; i < pts.length; i++) { const p = window.__cgHelpers.pt(pts[i][0], pts[i][1]); const type = i === 0 ? 'pointerdown' : (i === pts.length - 1 ? 'pointerup' : 'pointermove'); c.dispatchEvent(new PointerEvent(type, { bubbles: true, clientX: p.x, clientY: p.y, button: 0, buttons: i === pts.length - 1 ? 0 : 1, pointerId: 1, pointerType: 'mouse' })); } })(); true`);
  await sleep(100);
  const lasso = await evalJs(`window.CPGimp.current().wasm.cp_selection_count()`);
  check('lasso selection selects pixels', lasso > 500, `count=${lasso}`);

  // grayscale filter + undo/redo on the background layer
  await evalJs(`window.__cgHelpers.btn('None'); true`);
  await sleep(60);
  const h3 = await hash();
  await evalJs(`window.__cgHelpers.fx('Grayscale'); true`);
  await sleep(250);
  const h4 = await hash();
  check('grayscale filter changes pixels', h3 !== h4);
  await evalJs(`window.__cgHelpers.btn('Undo'); true`);
  await sleep(100);
  check('undo restores the previous pixels', (await hash()) === h3);
  await evalJs(`window.__cgHelpers.btn('Redo'); true`);
  await sleep(100);
  check('redo re-applies the filter', (await hash()) === h4);

  // add layer
  await evalJs(`window.__cgHelpers.btn('+ Layer'); true`);
  await sleep(80);
  const layers = await evalJs(`window.CPGimp.current().wasm.cp_layer_count()`);
  check('add layer grows the layer stack', layers === 2, `layers=${layers}`);

  // crop tool
  await evalJs(`window.__cgHelpers.btn('Crop'); window.__cgHelpers.drag(0.05, 0.05, 0.95, 0.95, 8); true`);
  await sleep(150);
  const dims = await evalJs(`[window.CPGimp.current().wasm.cp_w(), window.CPGimp.current().wasm.cp_h()]`);
  check('crop resizes the document', dims[0] < 960 && dims[1] < 600, `${dims[0]}x${dims[1]}`);

  // PNG export via the browser encoder
  await evalJs(`window.__cgHelpers.btn('Export PNG'); true`);
  await sleep(500);
  const exp = await evalJs(`JSON.stringify(window.CPGimp.getLastExport())`);
  let parsed = null;
  try { parsed = JSON.parse(exp); } catch (err) {}
  check('export PNG produces a PNG blob', !!(parsed && parsed.name === 'cgimp-export.png' && parsed.bytes > 1000 && parsed.width === dims[0]), exp);
} catch (err) {
  check('cgimp browser run', false, String(err && err.message || err));
} finally {
  try { if (ws) ws.close(); } catch (err) {}
  chrome.kill('SIGKILL');
  try { fs.rmSync(profile, { recursive: true, force: true }); } catch (err) {}
}

if (failures) {
  console.log(`\n${failures} cgimp browser check(s) failed`);
  process.exit(1);
}
console.log('\nall cgimp browser checks passed');
