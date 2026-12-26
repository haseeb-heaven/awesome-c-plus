/*
 * cody_browser.mjs — drive the Cody browser code editor in headless Chrome
 * over the DevTools protocol (no npm packages) to prove the wasm editor core
 * loads in a real browser, that typing changes the buffer and the canvas, and
 * that find, line comment, undo and tabs work.
 *
 *   node tests/wasm/cody_browser.mjs [path-to-repo-root] [screenshot.png]
 *
 * Skips (exit 0 with a SKIP line) when Chrome/Chromium is not installed.
 */
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(process.argv[2] || path.resolve(here, '..', '..'));
const shotPath = process.argv[3] || process.env.CODY_SHOT || '';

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
  console.log('SKIP cody browser test: no Chrome/Chromium binary found');
  process.exit(0);
}

let failures = 0;
function check(name, cond, detail) {
  console.log(`  ${cond ? 'PASS' : 'FAIL'} ${name}${detail ? ' — ' + detail : ''}`);
  if (!cond) failures++;
}

const port = 9300 + Math.floor(Math.random() * 400);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'cody-cdp-'));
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
  const typeText = async (text) => {
    for (const ch of text) {
      await send('Input.dispatchKeyEvent', { type: 'keyDown', text: ch, key: ch, unmodifiedText: ch });
      await send('Input.dispatchKeyEvent', { type: 'keyUp', key: ch });
    }
  };
  const pressKey = async (key, code, modifiers, vk) => {
    const base = { key, code: code || key, windowsVirtualKeyCode: vk || 0, nativeVirtualKeyCode: vk || 0, modifiers: modifiers || 0 };
    await send('Input.dispatchKeyEvent', { ...base, type: 'rawKeyDown' });
    await send('Input.dispatchKeyEvent', { ...base, type: 'keyUp' });
  };

  await send('Page.enable');
  await send('Runtime.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 1080, deviceScaleFactor: 1, mobile: false });
  await send('Page.navigate', { url: `file://${repo}/web/index.html?app=cody` });

  let ready = false;
  for (let i = 0; i < 120; i++) {
    await sleep(150);
    ready = await evalJs(`(() => { const h = window.CPCody && window.CPCody.current(); return !!(h && h.wasm && h.wasm.cp_doc_count() === 5); })()`);
    if (ready) break;
  }
  if (!ready) console.log('  debug:', await evalJs('JSON.stringify({cody: typeof window.CPCody, href: location.href, docs: window.CPCody && window.CPCody.current() ? window.CPCody.current().wasm.cp_doc_count() : -1})'));
  check('browser loads cody.wasm and opens the five sample tabs', ready);

  const text = () => evalJs(`window.CPCody.current().text()`);
  const hash = () => evalJs(`window.CPCody.current().pixelHash() >>> 0`);
  const status = () => evalJs(`document.querySelector('.cody-status').textContent`);
  const count = () => evalJs(`document.querySelector('.cody-count').textContent`);

  const t0 = await text();
  check('the first tab is the C+ sample', t0.includes('int main(void)') && t0.includes('#include <stdio.h>'), `${t0.length} bytes`);
  check('status bar shows the language and line count', /C\/C\+\+/.test(await status()) && /lines/.test(await status()), await status());

  // 1. type text at the top of the buffer: the buffer and the canvas must change
  const h0 = await hash();
  await evalJs(`(() => { const h = window.CPCody.current(); h.state.docs[0].cursor = 0; h.state.docs[0].anchor = 0; h.redraw(); return true; })()`);
  await evalJs(`document.querySelector('.cody-input').focus(); true`);
  await typeText('/* typed in the browser */\n');
  await sleep(120);
  const t1 = await text();
  const h1 = await hash();
  const typed = '/* typed in the browser */\n';
  check('typing inserts into the wasm piece-table buffer', t1.startsWith(typed) && t1.length >= t0.length + typed.length - 1, `${t0.length} -> ${t1.length} bytes`);
  check('typing repaints the editor canvas', h0 !== h1, `hash ${h0} -> ${h1}`);

  // 2. find bar: literal search reports the match count and selects the hit
  const cnt = await evalJs(`window.CPCody.current().findBar('int')`);
  await sleep(80);
  check('find bar counts the matches', /of 9/.test(cnt), cnt);
  const sel = await evalJs(`(() => { const c = window.CPCody.current().cursor(); return [c.anchor, c.cursor]; })()`);
  check('find selects the match', sel[1] - sel[0] === 3, `selection ${sel[0]}..${sel[1]}`);
  const h2 = await hash();
  await evalJs(`document.querySelector('.cody-next').click(); true`);
  await sleep(80);
  check('find next moves the selection and redraws', (await hash()) !== h2 || (await count()).trim() !== cnt.trim(), await count());

  // 3. regex mode
  await evalJs(`document.querySelector('.cody-re').click(); document.querySelector('.cody-find').value = '[0-9]+'; document.querySelector('.cody-find').dispatchEvent(new Event('input')); true`);
  await sleep(80);
  check('regex search finds the numeric literals', /of [1-9][0-9]*/.test(await count()), await count());
  await evalJs(`document.querySelector('.cody-re').click(); true`);

  // 4. line comment + undo through the real keyboard path
  await evalJs(`(() => { const h = window.CPCody.current(); h.state.docs[0].cursor = 0; h.state.docs[0].anchor = 0; h.redraw(); return true; })()`);
  await evalJs(`document.querySelector('.cody-comment').click(); true`);
  await sleep(80);
  const t2 = await text();
  check('toggle line comment inserts the language comment prefix', t2.startsWith('// /* typed in the browser */'), JSON.stringify(t2.slice(0, 40)));
  await evalJs(`document.querySelector('.cody-input').focus(); true`);
  await pressKey('z', 'KeyZ', 4, 90);
  await sleep(120);
  const t3 = await text();
  check('Cmd+Z undoes the line comment', t3.startsWith('/* typed in the browser */'), JSON.stringify(t3.slice(0, 40)));

  // 5. a second tab is a separate document
  await evalJs(`document.querySelectorAll('.cody-tab')[1].click(); true`);
  await sleep(120);
  const t4 = await text();
  check('switching tabs opens a different document', t4.includes('class Buffer') && t4 !== t3, `${t4.length} bytes`);
  await evalJs(`document.querySelectorAll('.cody-tab')[2].click(); true`);
  await sleep(100);
  check('third tab is the JavaScript sample', (await text()).includes('export function emit'));
  await evalJs(`document.querySelectorAll('.cody-tab')[0].click(); true`);
  await sleep(100);
  check('switching back keeps the edited buffer', (await text()).startsWith('/* typed in the browser */'));

  // 6. indent detection + bracket matching from the shared core
  const indent = await evalJs(`(() => { const w = window.CPCody.current().wasm; const out = w.cp_alloc(16); const ok = w.cp_indent(0, out); const a = new Int32Array(w.memory.buffer, out, 2); w.cp_free(out); return [ok, a[0], a[1]]; })()`);
  check('indent detection reports the style of the C+ sample', indent[1] === 0 && indent[2] === 4, JSON.stringify(indent));
  const br = await evalJs(`(() => { const w = window.CPCody.current().wasm; const doc = window.CPCody.current().state.docs[0]; const p = w.cp_text_ptr(doc.idx); const bytes = new Uint8Array(w.memory.buffer, p, w.cp_doc_len(doc.idx)); const needle = 'main(void) {'; let at = -1; for (let i = 0; i + needle.length <= bytes.length; i++) { let ok = true; for (let k = 0; k < needle.length; k++) if (bytes[i + k] !== needle.charCodeAt(k)) { ok = false; break; } if (ok) { at = i + 'main(void) '.length; break; } } const out = w.cp_alloc(16); const ok = w.cp_bracket(doc.idx, at, out); const a = new Int32Array(w.memory.buffer, out, 2); w.cp_free(out); return [ok, a[0], a[1], at]; })()`);
  check('bracket matching pairs the main() braces', br[0] === 1 && br[1] === br[3] && br[2] > br[1], JSON.stringify(br));

  if (shotPath) {
    await sleep(150);
    const shot = await send('Page.captureScreenshot', { format: 'png' });
    fs.mkdirSync(path.dirname(shotPath), { recursive: true });
    fs.writeFileSync(shotPath, Buffer.from(shot.data, 'base64'));
    console.log('  saved screenshot ' + shotPath);
  }
} catch (err) {
  check('cody browser run', false, String(err && err.message || err));
} finally {
  try { if (ws) ws.close(); } catch (err) {}
  chrome.kill('SIGKILL');
  try { fs.rmSync(profile, { recursive: true, force: true }); } catch (err) {}
}

if (failures) {
  console.log(`\n${failures} cody browser check(s) failed`);
  process.exit(1);
}
console.log('\nall cody browser checks passed');
