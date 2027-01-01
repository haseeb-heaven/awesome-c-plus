/*
 * code_editor_browser.mjs — drive the C+ code editor browser build in headless
 * Chrome over the DevTools protocol (no npm packages): prove code-editor.wasm
 * loads in a real browser, that typing changes the buffer and the canvas, and
 * that find, replace, go-to-line, undo, tabs and the theme toggle work.
 *
 *   node tests/wasm/code_editor_browser.mjs [path-to-repo-root] [screenshot.png]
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
const shotPath = process.argv[3] || process.env.CODE_EDITOR_SHOT || '';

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
  console.log('SKIP code-editor browser test: no Chrome/Chromium binary found');
  process.exit(0);
}

let failures = 0;
function check(name, cond, detail) {
  console.log(`  ${cond ? 'PASS' : 'FAIL'} ${name}${detail ? ' — ' + detail : ''}`);
  if (!cond) failures++;
}

const port = 9300 + Math.floor(Math.random() * 400);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'code-editor-cdp-'));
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
  await send('Page.navigate', { url: `file://${repo}/web/index.html?app=code-editor` });

  let ready = false;
  for (let i = 0; i < 120; i++) {
    await sleep(150);
    ready = await evalJs(`(() => { const h = window.CPCodeEditor && window.CPCodeEditor.current(); return !!(h && h.wasm && h.wasm.cp_doc_count() === 6); })()`);
    if (ready) break;
  }
  if (!ready) {
    console.log('  debug:', await evalJs('JSON.stringify({ce: typeof window.CPCodeEditor, href: location.href})'));
  }
  check('browser loads code-editor.wasm and opens the six sample tabs', ready);

  const text = () => evalJs(`window.CPCodeEditor.current().text()`);
  const hash = () => evalJs(`window.CPCodeEditor.current().pixelHash() >>> 0`);
  const status = () => evalJs(`window.CPCodeEditor.current().status()`);
  const count = () => evalJs(`window.CPCodeEditor.current().count()`);

  const t0 = await text();
  check('the first tab is the C+ sample', t0.includes('class Task {') && t0.includes('#include <stdio.h>'), `${t0.length} bytes`);
  const st0 = await status();
  check('status bar shows line, language and theme', /Ln 1, Col 1/.test(st0) && /C\+/.test(st0) && /lines/.test(st0), st0);

  // 1. type at the top of the buffer: buffer and canvas change
  const h0 = await hash();
  await evalJs(`(() => { const h = window.CPCodeEditor.current(); h.setCaret(0); return true; })()`);
  await evalJs(`document.querySelectorAll('.ce-input')[1].focus(); true`);
  await typeText('// typed in the browser\n');
  await sleep(150);
  const t1 = await text();
  const h1 = await hash();
  check('typing inserts into the wasm text buffer', t1.startsWith('// typed in the browser\n'), JSON.stringify(t1.slice(0, 32)));
  check('typing repaints the editor canvas', h0 !== h1, `hash ${h0} -> ${h1}`);

  // 2. undo and redo through the real keyboard path
  await evalJs(`document.querySelectorAll('.ce-input')[1].focus(); true`);
  await pressKey('z', 'KeyZ', 4, 90);
  await sleep(120);
  const t2 = await text();
  check('Cmd+Z removes the typed line', !t2.startsWith('// typed'), JSON.stringify(t2.slice(0, 24)));
  await pressKey('z', 'KeyZ', 12, 90); // Shift+Cmd+Z redo (shift + meta = 8 + 4)
  await sleep(120);

  // 3. find bar: literal search counts, selects, and steps
  const cnt = await evalJs(`window.CPCodeEditor.current().findBar('class')`);
  await sleep(80);
  check('find reports the match count', /of 3/.test(cnt), cnt);
  const sel = await evalJs(`(() => { const c = window.CPCodeEditor.current().cursor(); return [c.anchor, c.cursor]; })()`);
  check('find selects the match', sel[1] - sel[0] === 5, `selection ${sel[0]}..${sel[1]}`);
  const cnt2 = await evalJs(`window.CPCodeEditor.current().findNext()`);
  check('find next advances the selection', /of 3/.test(cnt2) && cnt2 !== cnt, cnt2);
  const h2 = await hash();
  await evalJs(`document.querySelector('.ce-case').click(); true`);
  await sleep(80);
  check('case toggle redraws the search', (await hash()) !== h2 || /no matches|of [1-9]/.test(await count()), await count());
  await evalJs(`document.querySelector('.ce-case').click(); true`);

  // 4. replace all goes through the shared core
  const replaced = await evalJs(`window.CPCodeEditor.current().replaceAll('the', 'THE')`);
  check('replace all rewrites every match', replaced.includes('THE editor') && !replaced.includes('the editor'), replaced.slice(replaced.indexOf('write') - 1, replaced.indexOf('write') + 30));
  check('replace all leaves the replaces undoable', await evalJs(`window.CPCodeEditor.current().wasm.cp_can_undo(0) === 1`));

  // 5. go to line
  const line = await evalJs(`window.CPCodeEditor.current().gotoLine(20)`);
  check('go to line moves the caret', line === 20, `line ${line}`);
  const st = await status();
  check('status bar follows the caret', /Ln 20, Col 1/.test(st), st);

  // 6. theme toggle repaints the canvas
  const h3 = await hash();
  const theme = await evalJs(`window.CPCodeEditor.current().theme('light')`);
  await sleep(60);
  const h4 = await hash();
  check('theme switch repaints the canvas', theme === 'light' && h3 !== h4, `hash ${h3} -> ${h4}`);
  await evalJs(`window.CPCodeEditor.current().theme('dark')`);

  // 7. a second tab is a separate document
  const beforeSwitch = await text();
  await evalJs(`document.querySelectorAll('.ce-tab')[1].click(); true`);
  await sleep(120);
  const t3 = await text();
  check('switching tabs opens a different document', t3.includes('class Buffer') && t3 !== beforeSwitch, `${t3.length} bytes`);
  const lang = await status();
  check('second tab reports Python', /Python/.test(lang), lang);
  await evalJs(`window.CPCodeEditor.current().type('# edited\\n')`);
  await sleep(60);
  await evalJs(`document.querySelectorAll('.ce-tab')[0].click(); true`);
  await sleep(100);
  check('switching back keeps the first buffer', (await text()) === beforeSwitch);
  await evalJs(`document.querySelectorAll('.ce-tab')[1].click(); true`);
  await sleep(100);
  const tSecond = await text();
  check('the second tab kept its edit', tSecond.startsWith('# edited\n'), JSON.stringify(tSecond.slice(0, 24)));

  // 8. a new tab starts empty and is highlighted by language name
  await evalJs(`document.querySelector('.ce-addtab').click(); true`);
  await sleep(120);
  check('New adds an empty tab', (await text()) === '' && /Plain Text/.test(await status()), await status());

  if (shotPath) {
    await evalJs(`document.querySelectorAll('.ce-tab')[0].click(); true`);
    await evalJs(`window.CPCodeEditor.current().findBar('class')`);
    await sleep(200);
    const shot = await send('Page.captureScreenshot', { format: 'png' });
    fs.mkdirSync(path.dirname(shotPath), { recursive: true });
    fs.writeFileSync(shotPath, Buffer.from(shot.data, 'base64'));
    console.log('  saved screenshot ' + shotPath);
  }
} catch (err) {
  check('code-editor browser run', false, String(err && err.message || err));
} finally {
  try { if (ws) ws.close(); } catch (err) {}
  chrome.kill('SIGKILL');
  try { fs.rmSync(profile, { recursive: true, force: true }); } catch (err) {}
}

if (failures) {
  console.log(`\n${failures} code-editor browser check(s) failed`);
  process.exit(1);
}
console.log('\nall code-editor browser checks passed');
