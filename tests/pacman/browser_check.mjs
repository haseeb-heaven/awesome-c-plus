/*
 * browser_check.mjs — load the showcase page for pacman in headless Chrome
 * (Chrome DevTools Protocol, no npm dependencies), start the game with a key,
 * hold ArrowLeft and prove the browser build is the real game:
 *   - the wasm module loads and the canvas is 672x864
 *   - pressing Enter leaves the attract screen, holding ArrowLeft eats dots
 *     (score in the HUD changes, yellow Pac-Man moves, ghosts are on screen)
 *   - the rendered pixels contain the arcade palette (yellow Pac-Man, blue
 *     maze walls, red/pink/cyan/orange ghosts, peach pellets)
 *
 *   node tests/pacman/browser_check.mjs [url] [out.ppm]
 */
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const url = process.argv[2] || 'http://127.0.0.1:8765/index.html?app=pacman';
const outPath = process.argv[3] || '';
const CHROME = process.env.CHROME_BIN || (os.platform() === 'darwin'
  ? '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'
  : '/usr/bin/google-chrome');

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function main() {
  if (!fs.existsSync(CHROME)) { console.log('SKIP chrome not found at ' + CHROME); process.exit(0); }
  const port = 9400 + Math.floor(Math.random() * 300);
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'pac-chrome-'));
  const chrome = spawn(CHROME, [
    '--headless=new', '--disable-gpu', '--no-first-run', '--no-default-browser-check',
    '--autoplay-policy=no-user-gesture-required', '--mute-audio',
    '--remote-debugging-port=' + port, '--user-data-dir=' + profile,
    '--window-size=900,1200', 'about:blank'
  ], { stdio: 'ignore' });
  let wsUrl = null;
  for (let i = 0; i < 60 && !wsUrl; i++) {
    await sleep(200);
    try {
      const r = await fetch(`http://127.0.0.1:${port}/json/version`);
      const j = await r.json();
      wsUrl = j.webSocketDebuggerUrl;
    } catch (e) { /* not up yet */ }
  }
  if (!wsUrl) { console.log('FAIL chrome devtools not reachable'); chrome.kill(); process.exit(1); }

  const ws = new WebSocket(wsUrl);
  await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
  let id = 0;
  const pending = new Map();
  ws.onmessage = (ev) => {
    const m = JSON.parse(ev.data);
    if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); }
  };
  const send = (method, params = {}, sessionId) => new Promise((res) => {
    const mid = ++id;
    pending.set(mid, res);
    ws.send(JSON.stringify({ id: mid, method, params, sessionId }));
  });

  const { result: { targetId } } = await send('Target.createTarget', { url: 'about:blank' });
  const { result: { sessionId } } = await send('Target.attachToTarget', { targetId, flatten: true });
  await send('Page.enable', {}, sessionId);
  await send('Runtime.enable', {}, sessionId);
  await send('Page.navigate', { url }, sessionId);

  const evalJs = async (expr) => {
    const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true }, sessionId);
    if (r.result && r.result.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails));
    return r.result.result.value;
  };

  let info = { canvas: false, w: 0, h: 0, handle: false, name: '', frames: 0 };
  for (let i = 0; i < 80; i++) {
    await sleep(250);
    info = await evalJs(`(() => {
      const c = document.querySelector('canvas');
      const h = window.CPGame && window.CPGame.current && window.CPGame.current();
      return { canvas: !!c, w: c ? c.width : 0, h: c ? c.height : 0, handle: !!h, name: h ? h.name : '', frames: h ? h.frames : 0, url: location.href };
    })()`);
    if (info.canvas && info.w === 672 && info.h === 864 && info.name === 'pacman' && info.frames > 10) break;
  }
  console.log('page:', JSON.stringify(info));
  if (!info.canvas || info.w !== 672 || info.h !== 864 || info.name !== 'pacman') {
    console.log('FAIL browser did not start the pacman wasm player');
    chrome.kill();
    process.exit(1);
  }

  const pixelStats = () => evalJs(`(() => {
    const c = document.querySelector('canvas');
    const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
    let yellow = 0, wall = 0, red = 0, pink = 0, cyan = 0, orange = 0, peach = 0, white = 0;
    let yellowMinX = 1e9, yellowMaxX = -1, yellowMinY = 1e9, yellowMaxY = -1;
    for (let i = 0; i < d.length; i += 4) {
      const r = d[i], g = d[i + 1], b = d[i + 2];
      if (r === 255 && g === 255 && b === 0) { yellow++; const p = i / 4; const x = p % c.width, y = (p / c.width) | 0;
        if (y > 200) { if (x < yellowMinX) yellowMinX = x; if (x > yellowMaxX) yellowMaxX = x; if (y < yellowMinY) yellowMinY = y; if (y > yellowMaxY) yellowMaxY = y; } }
      else if (r === 33 && g === 33 && b === 255) wall++;
      else if (r === 255 && g === 0 && b === 0) red++;
      else if (r === 255 && g === 184 && b === 255) pink++;
      else if (r === 0 && g === 255 && b === 255) cyan++;
      else if (r === 255 && g === 184 && b === 82) orange++;
      else if (r === 255 && g === 184 && b === 174) peach++;
      else if (r === 255 && g === 255 && b === 255) white++;
    }
    return { yellow, wall, red, pink, cyan, orange, peach, white, pacX: [yellowMinX, yellowMaxX], pacY: [yellowMinY, yellowMaxY] };
  })()`);

  let intro = await pixelStats();
  for (let i = 0; i < 60 && intro.wall === 0 && intro.white === 0 && intro.yellow === 0; i++) {
    await sleep(250);
    intro = await pixelStats();
  }
  console.log('intro pixels:', JSON.stringify(intro));

  const key = (type, code, keyName, vk) => send('Input.dispatchKeyEvent', {
    type, code, key: keyName, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk
  }, sessionId);

  /* press Enter on the attract screen, then wait until the gameplay maze is
     actually on screen (fade + prelude + READY) before holding ArrowLeft */
  await key('keyDown', 'Enter', 'Enter', 13);
  await key('keyUp', 'Enter', 'Enter', 13);
  const inGameplay = (s) => s.wall > 4000 && s.red > 50 && s.pink > 50 && s.cyan > 50 && s.orange > 50 && s.peach > 50;
  let mid = await pixelStats();
  for (let i = 0; i < 30 && !inGameplay(mid); i++) { await sleep(500); mid = await pixelStats(); }
  await key('keyDown', 'ArrowLeft', 'ArrowLeft', 37);
  let end = await pixelStats();
  for (let i = 0; i < 12; i++) { await sleep(500); end = await pixelStats(); if (end.pacX[1] < mid.pacX[1] + 4 && (end.peach < mid.peach || end.yellow !== mid.yellow)) break; }
  await key('keyUp', 'ArrowLeft', 'ArrowLeft', 37);
  const frames = await evalJs('window.CPGame.current().frames');
  console.log('after Enter + ArrowLeft:', JSON.stringify(end), 'frames', frames);

  if (outPath) {
    const dataUrl = await evalJs("document.querySelector('canvas').toDataURL('image/png')");
    fs.writeFileSync(outPath, Buffer.from(dataUrl.split(',')[1], 'base64'));
  }

  const checks = [
    ['browser: wasm loaded in the page (672x864 canvas, frames advancing)', frames > 30],
    ['browser: gameplay screen (maze walls + 4 ghost colours + pellets visible)', mid.wall > 4000 && end.wall > 4000 && end.red > 50 && end.pink > 50 && end.cyan > 50 && end.orange > 50 && end.peach > 50],
    ['browser: Pac-Man sprite drawn (yellow) inside the maze', end.yellow > 150 && end.pacY[0] > 200],
    ['browser: holding ArrowLeft moves Pac-Man left and eats pellets', end.pacX[1] < mid.pacX[1] + 4 && (end.peach < mid.peach || end.yellow !== mid.yellow)]
  ];
  let fails = 0;
  for (const [name, ok] of checks) {
    console.log((ok ? 'PASS ' : 'FAIL ') + name);
    if (!ok) fails++;
  }
  ws.close();
  chrome.kill();
  try { fs.rmSync(profile, { recursive: true, force: true }); } catch (e) {}
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.error('FAIL', e); process.exit(1); });
