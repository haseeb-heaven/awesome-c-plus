/*
 * cui.js — canvas harness for the Goose GUI apps compiled to WebAssembly
 * (calculator, pomodoro, e-journal, pixel-studio).
 *
 * Each module exports the same API (see web/wasm_shim/cui_app_wasm.h):
 *   cp_init(), cp_frame(dt), cp_fb()/cp_w()/cp_h()/cp_hash(),
 *   cp_pointer(x, y, state)   state 0 move, 1/2 left down/up, 3/4 right down/up
 *   cp_key(code, mods, down)  ASCII or SDL special codes, SDL_KMOD_* mods
 *   cp_text(utf8, len)        typed text for the focused editor
 *   cp_sound()                pending chime event
 *   cp_state()                app state as key=value;... pairs
 * The C+ app source is unchanged: apps/common/cui.hp draws the same UI into
 * the software RGBA framebuffer through the wasm SDL3 shim (web/wasm_shim).
 * Export files (pixel-studio PNG/PPM, e-journal backup JSON) land in the
 * module's virtual file system and are offered to the browser as downloads;
 * the e-journal database persists in localStorage and is seeded back into the
 * virtual FS before the next launch.
 */
(function () {
  'use strict';

  var SPECIAL_KEYS = {
    ArrowLeft: 128, ArrowRight: 129, ArrowUp: 130, ArrowDown: 131,
    Backspace: 8, Tab: 9, Enter: 13, Escape: 27, Delete: 127,
    Home: 132, End: 133, ' ': 32
  };
  var MOD_CTRL = 1, MOD_SHIFT = 2, MOD_ALT = 4, MOD_GUI = 8;

  var handle = null;
  var audio = null;

  function decode(b64) {
    var bin = atob(b64);
    var out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  function cstr(e, ptr) {
    if (!ptr) return '';
    var mem = new Uint8Array(e.memory.buffer);
    var end = ptr;
    while (end < mem.length && mem[end]) end++;
    return new TextDecoder().decode(mem.slice(ptr, end));
  }

  function readVfs(e, path) {
    var bytes = new TextEncoder().encode(path);
    var sp = e.shim_scratch();
    var mem = new Uint8Array(e.memory.buffer);
    mem.set(bytes, sp);
    mem[sp + bytes.length] = 0;
    var ptr = e.shim_vfs_ptr(sp);
    var len = e.shim_vfs_len(sp);
    if (!ptr || len <= 0) return null;
    return new Uint8Array(e.memory.buffer, ptr, len).slice();
  }

  function writeVfs(e, path, data) {
    var bytes = new TextEncoder().encode(path);
    var sp = e.shim_scratch();
    var mem = new Uint8Array(e.memory.buffer);
    mem.set(bytes, sp);
    mem[sp + bytes.length] = 0;
    var dataPtr = sp + bytes.length + 1;
    mem.set(data, dataPtr);
    e.shim_vfs_put(sp, dataPtr, data.length);
  }

  function listVfs(e) {
    var out = [];
    var n = e.shim_vfs_count();
    for (var i = 0; i < n; i++) {
      var p = e.shim_vfs_name(i);
      if (p) out.push(cstr(e, p));
    }
    return out;
  }

  function playChime() {
    var Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return;
    if (!audio) { try { audio = new Ctx(); } catch (e) { return; } }
    if (audio.state === 'suspended') audio.resume();
    var t = audio.currentTime;
    [523.25, 659.25, 783.99].forEach(function (f, i) {
      var osc = audio.createOscillator();
      var gain = audio.createGain();
      osc.type = 'sine';
      osc.frequency.setValueAtTime(f, t + i * 0.02);
      gain.gain.setValueAtTime(0.0001, t);
      gain.gain.exponentialRampToValueAtTime(0.12, t + 0.02);
      gain.gain.exponentialRampToValueAtTime(0.0005, t + 0.7);
      osc.connect(gain);
      gain.connect(audio.destination);
      osc.start(t);
      osc.stop(t + 0.75);
    });
  }

  function downloadBytes(name, bytes) {
    var blob = new Blob([bytes], { type: /\.json$/i.test(name) ? 'application/json' : 'application/octet-stream' });
    var url = URL.createObjectURL(blob);
    var a = document.createElement('a');
    a.href = url;
    a.download = name.split('/').pop() || 'download';
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    setTimeout(function () { URL.revokeObjectURL(url); }, 2000);
  }

  function stop() {
    if (!handle) return;
    handle.running = false;
    if (handle.raf) cancelAnimationFrame(handle.raf);
    if (handle.onKeyDown) window.removeEventListener('keydown', handle.onKeyDown);
    if (handle.onKeyUp) window.removeEventListener('keyup', handle.onKeyUp);
    if (handle.onBlur) window.removeEventListener('blur', handle.onBlur);
    if (handle.wrap && handle.wrap.parentNode) handle.wrap.parentNode.removeChild(handle.wrap);
    handle = null;
  }

  async function mount(body, opts) {
    stop();
    opts = opts || {};
    var name = opts.wasm;
    var b64 = (window.CP_WASM_B64 || {})[name];
    if (!b64) throw new Error('missing wasm bundle entry for ' + name);
    var mod = await WebAssembly.instantiate(decode(b64), {
      env: { now_ms: function () { return performance.now(); } }
    });
    var e = mod.instance.exports;

    var persistKey = opts.persist ? 'cp.cui.' + name + '.db' : null;
    if (persistKey) {
      try {
        var saved = window.localStorage.getItem(persistKey);
        if (saved) writeVfs(e, cstr(e, e.cp_db_path()), new TextEncoder().encode(saved));
      } catch (err) { saved = null; }
    }

    e.cp_init();
    var w = e.cp_w(), h = e.cp_h();

    var wrap = document.createElement('div');
    wrap.className = 'canvas-wrap';
    var canvas = document.createElement('canvas');
    canvas.id = 'screen';
    canvas.className = 'cui-canvas';
    canvas.width = w;
    canvas.height = h;
    canvas.tabIndex = 0;
    canvas.style.aspectRatio = w + ' / ' + h;
    wrap.appendChild(canvas);
    body.appendChild(wrap);
    canvas.focus();

    var ctx = canvas.getContext('2d');
    var img = ctx.createImageData(w, h);

    var hnd = {
      name: name, wasm: e, running: true, raf: 0, wrap: wrap, canvas: canvas,
      lastHash: -1, frames: 0, lastT: performance.now(), fps: 0, fpsAcc: 0, fpsFrames: 0,
      seen: {}, exporting: false
    };
    listVfs(e).forEach(function (p) { hnd.seen[p] = true; });
    handle = hnd;
    var persistPath = persistKey ? cstr(e, e.cp_db_path()) : null;
    var persistedLen = -1;

    function toCanvas(ev) {
      var r = canvas.getBoundingClientRect();
      var rw = r.width || 1, rh = r.height || 1;
      return [
        Math.round((ev.clientX - r.left) * canvas.width / rw),
        Math.round((ev.clientY - r.top) * canvas.height / rh)
      ];
    }

    function sendPointer(ev, state) {
      var p = toCanvas(ev);
      e.cp_pointer(p[0], p[1], state);
    }

    hnd.onPointerMove = function (ev) {
      if (ev.pointerType === 'touch') return;
      sendPointer(ev, 0);
    };
    hnd.onPointerDown = function (ev) {
      ev.preventDefault();
      if (canvas.focus) canvas.focus();
      if (ev.button === 2) sendPointer(ev, 3);
      else if (ev.button === 0 || ev.button === undefined) sendPointer(ev, 1);
    };
    hnd.onPointerUp = function (ev) {
      if (ev.button === 2) sendPointer(ev, 4);
      else if (ev.button === 0 || ev.button === undefined) sendPointer(ev, 2);
    };
    hnd.onPointerLeave = function () { e.cp_pointer(-1, -1, 0); };
    hnd.onContextMenu = function (ev) { ev.preventDefault(); };

    canvas.addEventListener('pointermove', hnd.onPointerMove);
    canvas.addEventListener('pointerdown', hnd.onPointerDown);
    canvas.addEventListener('pointerup', hnd.onPointerUp);
    canvas.addEventListener('pointerleave', hnd.onPointerLeave);
    canvas.addEventListener('contextmenu', hnd.onContextMenu);
    canvas.style.touchAction = 'none';
    canvas.style.cursor = 'pointer';

    function keyCode(ev) {
      if (Object.prototype.hasOwnProperty.call(SPECIAL_KEYS, ev.key)) return SPECIAL_KEYS[ev.key];
      if (ev.key && ev.key.length === 1) return ev.key.charCodeAt(0);
      return 0;
    }
    function modsOf(ev) {
      var m = 0;
      if (ev.ctrlKey) m |= MOD_CTRL;
      if (ev.shiftKey) m |= MOD_SHIFT;
      if (ev.altKey) m |= MOD_ALT;
      if (ev.metaKey) m |= MOD_GUI;
      return m;
    }

    hnd.onKeyDown = function (ev) {
      var code = keyCode(ev);
      if (!code) return;
      var mods = modsOf(ev);
      if (SPECIAL_KEYS[ev.key] !== undefined) ev.preventDefault();
      e.cp_key(code, mods, 1);
      if (ev.key.length === 1 && !(mods & (MOD_CTRL | MOD_GUI))) {
        var bytes = new TextEncoder().encode(ev.key);
        var sp = e.shim_scratch();
        new Uint8Array(e.memory.buffer).set(bytes, sp);
        e.cp_text(sp, bytes.length);
      }
    };
    hnd.onKeyUp = function (ev) {
      var code = keyCode(ev);
      if (!code) return;
      e.cp_key(code, modsOf(ev), 0);
    };
    hnd.onBlur = function () { e.cp_pointer(-1, -1, 0); };
    window.addEventListener('keydown', hnd.onKeyDown);
    window.addEventListener('keyup', hnd.onKeyUp);
    window.addEventListener('blur', hnd.onBlur);

    function checkExports() {
      if (hnd.exporting) return;
      var files = listVfs(e);
      for (var i = 0; i < files.length; i++) {
        var p = files[i];
        if (hnd.seen[p]) continue;
        hnd.seen[p] = true;
        var base = p.split('/').pop() || p;
        if (/^[^.]/.test(base) && /\.(png|ppm|json)$/i.test(base)) {
          hnd.exporting = true;
          var bytes = readVfs(e, p);
          if (bytes) downloadBytes(p, bytes);
          hnd.exporting = false;
        }
      }
    }

    function checkPersist() {
      if (!persistKey || !persistPath) return;
      var bytes = readVfs(e, persistPath);
      if (!bytes) return;
      if (bytes.length === persistedLen) return;
      persistedLen = bytes.length;
      try { window.localStorage.setItem(persistKey, new TextDecoder().decode(bytes)); } catch (err) {}
    }

    function tick(now) {
      if (!hnd.running) return;
      var dt = (now - hnd.lastT) / 1000;
      hnd.lastT = now;
      if (dt > 0.1) dt = 0.1;
      if (dt < 0) dt = 0;
      e.cp_frame(dt);
      var hash = e.cp_hash() >>> 0;
      if (hash !== hnd.lastHash) {
        hnd.lastHash = hash;
        var fb = new Uint8Array(e.memory.buffer, e.cp_fb(), w * h * 4);
        img.data.set(fb);
        ctx.putImageData(img, 0, 0);
      }
      if (e.cp_sound && e.cp_sound()) playChime();
      checkExports();
      checkPersist();
      hnd.frames++;
      hnd.fpsFrames++;
      hnd.fpsAcc += dt;
      if (hnd.fpsAcc >= 0.5) {
        hnd.fps = hnd.fpsFrames / hnd.fpsAcc;
        hnd.fpsFrames = 0;
        hnd.fpsAcc = 0;
        if (opts.onStats) opts.onStats({ frames: hnd.frames, fps: hnd.fps });
      }
      hnd.raf = requestAnimationFrame(tick);
    }

    if (opts.onStats) opts.onStats({ frames: 0, fps: 0 });
    hnd.raf = requestAnimationFrame(tick);
    return hnd;
  }

  window.CPCui = { mount: mount, stop: stop, current: function () { return handle; } };
})();
