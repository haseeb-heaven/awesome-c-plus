/*
 * tools_browser.mjs — drive the devbox, sysbench and sysmon showcase pages in
 * headless Chrome over the DevTools protocol (no npm packages) to prove the
 * three CLI/TUI wasm builds run in the real page:
 *
 *   devbox   terminal: uuid / b64 / hash / stats commands print real output
 *   sysbench terminal: `--quick --json` prints a parseable 4-benchmark report
 *   sysmon   terminal: `--once` / `--ansi-dump` render through the terminal
 *            harness (ANSI colours + cursor addressing become styled rows)
 *            live TUI: the frame API animates the panels and takes keys
 *
 *   node tests/wasm/tools_browser.mjs [path-to-repo-root]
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
  console.log('SKIP tools browser test: no Chrome/Chromium binary found');
  process.exit(0);
}

let failures = 0;
function check(name, cond, detail) {
  console.log(`  ${cond ? 'PASS' : 'FAIL'} ${name}${detail ? ' — ' + detail : ''}`);
  if (!cond) failures++;
}

const port = 9700 + Math.floor(Math.random() * 200);
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'tools-cdp-'));
const chrome = spawn(chromePath, [
  '--headless=new', '--disable-gpu', '--no-sandbox', '--hide-scrollbars',
  '--disable-background-networking', '--no-first-run', '--no-default-browser-check',
  `--remote-debugging-port=${port}`, '--window-size=1300,1200',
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
  const waitFor = async (expr, tries = 120, delay = 100) => {
    for (let i = 0; i < tries; i++) {
      if (await evalJs(expr)) return true;
      await sleep(delay);
    }
    return false;
  };

  await send('Page.enable');
  await send('Runtime.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 1200, deviceScaleFactor: 1, mobile: false });

  async function openApp(id) {
    await send('Page.navigate', { url: `file://${repo}/web/index.html?app=${id}` });
    const ok = await waitFor(`(() => { const t = document.getElementById('title'); return !!(t && t.textContent === ${JSON.stringify(id)}); })()`);
    check(`page opens ?app=${id}`, ok);
  }

  // run a command in the terminal harness and wait for its [exit N] marker
  async function runCmd(cmd) {
    return await evalJs(`(async () => {
      const input = document.querySelector('.term-input');
      const form = document.querySelector('.term-line');
      const out = document.querySelector('.term-out');
      const start = (out.textContent || '').length;
      input.value = ${JSON.stringify(cmd)};
      form.dispatchEvent(new Event('submit', { bubbles: true, cancelable: true }));
      for (let i = 0; i < 500; i++) {
        await new Promise((r) => setTimeout(r, 30));
        const slice = (out.textContent || '').slice(start);
        if (slice.includes('[exit ')) return slice;
      }
      return (out.textContent || '').slice(start);
    })()`);
  }

  // ---- devbox ----------------------------------------------------------
  await openApp('devbox');
  await waitFor(`!!document.querySelector('.term-input')`);
  let out = await runCmd('devbox uuid -n 2');
  check('devbox uuid runs in the terminal', /[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}/.test(out), out.slice(0, 80));
  check('devbox uuid output is colour-rendered', await evalJs(`!!document.querySelector('.term-out .term-ansi .ansi-row')`));
  out = await runCmd('devbox b64 encode "hello wasm"');
  check('devbox b64 encode', out.includes('aGVsbG8gd2FzbQ=='), out.trim().slice(0, 60));
  out = await runCmd('devbox hash "hello wasm"');
  check('devbox hash', out.includes('0xf348081912ef674a'));
  out = await runCmd('devbox stats /demo.txt');
  check('devbox stats on the virtual FS', out.includes('bytes: 57') && out.includes('lines: 3') && out.includes('words: 11'), out.trim().slice(0, 120));

  // ---- sysbench --------------------------------------------------------
  await openApp('sysbench');
  out = await runCmd('sysbench --quick --json');
  const jsonMatch = out.match(/\{[\s\S]*\}/);
  let parsed = null;
  try { parsed = JSON.parse(jsonMatch ? jsonMatch[0] : ''); } catch (err) {}
  check('sysbench --quick --json prints JSON', !!(parsed && parsed.mode === 'quick' && parsed.results.length === 4) &&
    !!parsed && parsed.results.every((r) => r.elapsed_ms > 0 && r.rate > 0),
    parsed ? parsed.results.map((r) => r.name).join(', ') : out.slice(0, 80));
  out = await runCmd('sysbench --quick --no-color');
  check('sysbench text report', out.includes('Prime Sieve (200K)') && out.includes('Total elapsed:') && out.includes('\u2588'));

  // ---- sysmon: live TUI --------------------------------------------------
  await openApp('sysmon');
  const liveOk = await waitFor(`(() => { const s = document.querySelector('.sysmon-screen'); return !!(s && s.querySelectorAll('.ansi-row').length >= 20); })()`);
  check('sysmon live TUI renders ANSI rows', liveOk);
  const frame0 = await evalJs(`document.querySelector('.sysmon-screen').textContent`);
  check('sysmon live TUI shows the header and simulated machine', frame0.includes('HEAVEN SYSMON') && frame0.includes('wasm-sandbox') && frame0.includes('Wasm Virtual CPU'));
  check('sysmon live TUI shows CPU/RAM/disk/process panels', frame0.includes('CPU') && frame0.includes('RAM') && frame0.includes('Disks') && frame0.includes('Processes'));
  const before = await evalJs(`document.querySelector('.sysmon-screen').textContent`);
  await sleep(1400);
  const after = await evalJs(`document.querySelector('.sysmon-screen').textContent`);
  check('sysmon live TUI refreshes its telemetry', before !== after);
  await evalJs(`(() => { const s = document.querySelector('.sysmon-screen'); s.focus(); s.dispatchEvent(new KeyboardEvent('keydown', { key: 't', bubbles: true, cancelable: true })); })(); true`);
  await sleep(120);
  const themed = await evalJs(`document.querySelector('.sysmon-screen').textContent`);
  check('sysmon live TUI theme key redraws', themed.includes('HEAVEN SYSMON') && themed !== after, '');
  await evalJs(`(() => { const s = document.querySelector('.sysmon-screen'); s.dispatchEvent(new KeyboardEvent('keydown', { key: 'c', bubbles: true, cancelable: true })); })(); true`);
  await sleep(120);
  const sorted = await evalJs(`document.querySelector('.sysmon-screen').textContent`);
  check('sysmon live TUI CPU sort key redraws', sorted.includes('HEAVEN SYSMON'));

  // ---- sysmon: terminal modes -------------------------------------------
  await evalJs(`[...document.querySelectorAll('.examples button')].find((b) => b.textContent.includes('--once')).click(); true`);
  await waitFor(`!!document.querySelector('.term-input')`);
  await waitFor(`(document.querySelector('.term-out')?.textContent || '').includes('[exit 0]')`);
  const onceOut = await evalJs(`document.querySelector('.term-out').textContent`);
  check('sysmon --once in the terminal', onceOut.includes('HEAVEN SYSMON') && onceOut.includes('wasm-sandbox') && onceOut.includes('wasm-compiler'));
  await runCmd('sysmon --ansi-dump');
  const ansiRows = await evalJs(`document.querySelectorAll('.term-out .term-ansi .ansi-row').length`);
  const ansiText = await evalJs(`(() => { const n = document.querySelector('.term-out .term-ansi'); return n ? n.textContent : ''; })()`);
  check('sysmon --ansi-dump renders as an ANSI screen', ansiRows >= 20 && ansiText.includes('HEAVEN SYSMON') && ansiText.includes('wasm-sandbox'),
    `rows=${ansiRows}`);
  const rawEsc = await evalJs(`(document.querySelector('.term-out').textContent || '').includes('\\x1b[')`);
  check('terminal output has no raw escape codes', rawEsc === false);
} catch (err) {
  check('tools browser run', false, String(err && err.message || err));
} finally {
  try { if (ws) ws.close(); } catch (err) {}
  chrome.kill('SIGKILL');
  try { fs.rmSync(profile, { recursive: true, force: true }); } catch (err) {}
}

if (failures) {
  console.log(`\n${failures} tools browser check(s) failed`);
  process.exit(1);
}
console.log('\nall tools browser checks passed');
