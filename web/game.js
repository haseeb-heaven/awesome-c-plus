/*
 * game.js — canvas harness for the C+ WebAssembly game targets.
 *
 * Every game wasm exports the same small API (see games-3d/<game>/wasm):
 *   cp_init() -> pixel count (0 on failure)
 *   cp_frame(dt, held, pressed)  — advance one tick and render into the buffer
 *   cp_fb()  -> pointer to RGBA8888 pixels, cp_w() / cp_h(), cp_hash()
 * The key bitmask below mirrors web/wasm_shim/game_keys.h.
 */
(function () {
  'use strict';

  var KEY_BITS = {
    ArrowUp: 1 << 0, ArrowDown: 1 << 1, ArrowLeft: 1 << 2, ArrowRight: 1 << 3,
    KeyW: 1 << 4, KeyA: 1 << 5, KeyS: 1 << 6, KeyD: 1 << 7,
    Space: 1 << 8, ShiftLeft: 1 << 9, ShiftRight: 1 << 9,
    KeyQ: 1 << 10, KeyE: 1 << 11, KeyR: 1 << 12, KeyG: 1 << 13, KeyX: 1 << 14,
    Digit1: 1 << 15, Digit2: 1 << 16, Digit3: 1 << 17, Digit4: 1 << 18,
    Equal: 1 << 19, NumpadAdd: 1 << 19, Minus: 1 << 20, NumpadSubtract: 1 << 20
  };

  var handle = null;

  function decode(b64) {
    var bin = atob(b64);
    var out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  function stop() {
    if (!handle) return;
    handle.running = false;
    if (handle.raf) cancelAnimationFrame(handle.raf);
    if (handle.onKeyDown) window.removeEventListener('keydown', handle.onKeyDown);
    if (handle.onKeyUp) window.removeEventListener('keyup', handle.onKeyUp);
    if (handle.onBlur) window.removeEventListener('blur', handle.onBlur);
    handle = null;
  }

  async function start(name, opts) {
    stop();
    opts = opts || {};
    var canvas = opts.canvas;
    var b64 = (window.CP_WASM_B64 || {})[name];
    if (!b64) throw new Error('missing wasm bundle entry for ' + name);
    var bytes = decode(b64);
    var mod = await WebAssembly.instantiate(bytes, { env: { now_ms: function () { return performance.now(); } } });
    var e = mod.instance.exports;
    var w = e.cp_w(), h = e.cp_h();
    e.cp_init();
    canvas.width = w;
    canvas.height = h;
    var ctx = canvas.getContext('2d');
    var img = ctx.createImageData(w, h);

    var hnd = {
      name: name, running: true, raf: 0,
      held: 0, pressed: 0, frames: 0, fps: 0,
      lastT: performance.now(), acc: 0, fpsAcc: 0, fpsFrames: 0
    };
    handle = hnd;

    hnd.onKeyDown = function (ev) {
      var bit = KEY_BITS[ev.code];
      if (!bit) return;
      ev.preventDefault();
      if (!(hnd.held & bit)) hnd.pressed |= bit;
      hnd.held |= bit;
    };
    hnd.onKeyUp = function (ev) {
      var bit = KEY_BITS[ev.code];
      if (!bit) return;
      ev.preventDefault();
      hnd.held &= ~bit;
    };
    hnd.onBlur = function () { hnd.held = 0; };
    window.addEventListener('keydown', hnd.onKeyDown);
    window.addEventListener('keyup', hnd.onKeyUp);
    window.addEventListener('blur', hnd.onBlur);

    function tick(now) {
      if (!hnd.running) return;
      var dt = (now - hnd.lastT) / 1000;
      hnd.lastT = now;
      if (dt > 0.1) dt = 0.1;
      if (dt < 0) dt = 0;
      // Marrow raytraces 480x300 in software; render it at ~30 Hz so the
      // camera still feels smooth instead of flooding the main thread.
      if (name === 'marrow') {
        hnd.acc += dt;
        if (hnd.acc < 1 / 30) { hnd.raf = requestAnimationFrame(tick); return; }
        dt = hnd.acc;
        hnd.acc = 0;
      }
      e.cp_frame(dt, hnd.held, hnd.pressed);
      hnd.pressed = 0;
      var mem = e.memory.buffer;
      var fb = e.cp_fb();
      img.data.set(new Uint8Array(mem, fb, w * h * 4));
      ctx.putImageData(img, 0, 0);
      hnd.frames++;
      hnd.fpsFrames++;
      hnd.fpsAcc += dt;
      if (hnd.fpsAcc >= 0.5) {
        hnd.fps = hnd.fpsFrames / hnd.fpsAcc;
        hnd.fpsFrames = 0; hnd.fpsAcc = 0;
        if (opts.onStats) opts.onStats({ fps: hnd.fps, frames: hnd.frames, extra: e.cp_boids ? e.cp_boids() : 0, autopilot: e.cp_autopilot ? e.cp_autopilot() : 0 });
      }
      hnd.raf = requestAnimationFrame(tick);
    }
    hnd.raf = requestAnimationFrame(tick);
    return hnd;
  }

  window.CPGame = { start: start, stop: stop, current: function () { return handle; } };
})();
