/*
 * game.js — canvas harness for the C+ WebAssembly game targets.
 *
 * Every game wasm exports the same small API (see games/<game>/wasm):
 *   cp_init() -> pixel count (0 on failure)
 *   cp_frame(dt, held, pressed)  — advance one tick and render into the buffer
 *   cp_fb()  -> pointer to RGBA8888 pixels, cp_w() / cp_h(), cp_hash()
 * Optional: cp_sound() returns a pending sound id (1..5) for WebAudio.
 * The key bitmask below mirrors web/wasm_shim/game_keys.h.  Games receive
 * keyboard input, swipe gestures and an on-screen D-pad (touch/mouse).
 */
(function () {
  'use strict';

  var KEY_BITS = {
    ArrowUp: 1 << 0, ArrowDown: 1 << 1, ArrowLeft: 1 << 2, ArrowRight: 1 << 3,
    KeyW: 1 << 4, KeyA: 1 << 5, KeyS: 1 << 6, KeyD: 1 << 7,
    Space: 1 << 8, ShiftLeft: 1 << 9, ShiftRight: 1 << 9,
    KeyQ: 1 << 10, KeyE: 1 << 11, KeyR: 1 << 12, KeyG: 1 << 13, KeyX: 1 << 14,
    Digit1: 1 << 15, Digit2: 1 << 16, Digit3: 1 << 17, Digit4: 1 << 18,
    Equal: 1 << 19, NumpadAdd: 1 << 19, Minus: 1 << 20, NumpadSubtract: 1 << 20,
    KeyP: 1 << 21, KeyM: 1 << 22, Enter: 1 << 23,
    ControlLeft: 1 << 24, ControlRight: 1 << 24, Escape: 1 << 25,
    Tab: 1 << 26, KeyY: 1 << 27, KeyN: 1 << 28, Digit5: 1 << 29,
    KeyC: 1 << 30, KeyF: 1 << 31
  };

  var handle = null;
  var audio = null;

  function decode(b64) {
    var bin = atob(b64);
    var out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  function ensureAudio() {
    if (audio) return audio;
    var Ctx = window.AudioContext || window.webkitAudioContext;
    if (!Ctx) return null;
    try { audio = new Ctx(); } catch (e) { audio = null; }
    return audio;
  }

  function resumeAudio() {
    var ctx = ensureAudio();
    if (ctx && ctx.state === 'suspended') ctx.resume();
  }

  /* Synthesised tones for cp_sound() ids; each game maps ids to its own
   * events (pellet, step, crash, win, ...). */
  var TONES = {
    1: { f: 880, d: 0.05, w: 'square', g: 0.06 },
    2: { f: 240, d: 0.10, w: 'sawtooth', g: 0.07 },
    3: { f: 1180, d: 0.10, w: 'triangle', g: 0.08 },
    4: { f: 196, d: 0.28, w: 'sawtooth', g: 0.08 },
    5: { f: 660, d: 0.16, w: 'square', g: 0.06 }
  };

  /* The Pac-Man intro tune and arcade sound ids (1 chomp, 2 energizer,
   * 3 ghost eaten, 4 death, 5 round clear, 6 fruit, 7 prelude jingle,
   * 8 siren, 9 frightened wobble), played as square waves like the arcade. */
  var PAC_TONES = {
    1: { f: 300, d: 0.055, w: 'square', g: 0.05 },
    2: { f: 230, d: 0.2, w: 'square', g: 0.06, to: 120 },
    3: { f: 320, d: 0.3, w: 'square', g: 0.07, to: 1220 },
    4: { f: 760, d: 1.0, w: 'sawtooth', g: 0.08, to: 90 },
    5: { f: 660, d: 0.3, w: 'square', g: 0.06 },
    6: { f: 880, d: 0.18, w: 'triangle', g: 0.07, to: 1400 },
    7: { seq: [
      [493.88, .105], [987.77, .105], [739.99, .105], [622.25, .105], [987.77, .105], [739.99, .105], [622.25, .21],
      [523.25, .105], [1046.5, .105], [783.99, .105], [659.25, .105], [1046.5, .105], [783.99, .105], [659.25, .21],
      [493.88, .105], [987.77, .105], [739.99, .105], [622.25, .105], [987.77, .105], [739.99, .105], [622.25, .21],
      [622.25, .085], [659.25, .085], [698.46, .085], [698.46, .085], [739.99, .085], [783.99, .085],
      [783.99, .085], [830.61, .085], [880, .085], [987.77, .34]
    ] },
    8: { seq: [[385, .16], [300, .16], [385, .16], [300, .16], [385, .16], [300, .16], [385, .16]] },
    9: { seq: [[185, .09], [150, .09], [185, .09], [150, .09], [185, .09], [150, .09], [185, .09], [150, .09]] }
  };
  var pacChomp = 0;

  /* Per-game synthesised sound ids (the modules return the next pending id):
   * neon-breakout 1 brick / 2 paddle / 3 wall / 4 game over / 5 level clear,
   * sky-dash 1 jump / 2 coin / 3 shield / 4 wipeout,
   * super-goose 1 jump / 2 coin / 3 stomp / 4 feather / 5 clear / 6 checkpoint / 7 game over,
   * voxel-runner 1 pickup / 2 jump. */
  var GAME_TONES = {
    'neon-breakout': {
      1: { f: 680, d: 0.055, w: 'square', g: 0.05, to: 900 },
      2: { f: 330, d: 0.08, w: 'triangle', g: 0.06, to: 520 },
      3: { f: 900, d: 0.035, w: 'square', g: 0.04 },
      4: { f: 260, d: 0.42, w: 'sawtooth', g: 0.08, to: 90 },
      5: { f: 660, d: 0.26, w: 'triangle', g: 0.07, to: 1320 }
    },
    'sky-dash': {
      1: { f: 520, d: 0.12, w: 'square', g: 0.05, to: 780 },
      2: { f: 980, d: 0.07, w: 'triangle', g: 0.06, to: 1320 },
      3: { f: 440, d: 0.2, w: 'triangle', g: 0.07, to: 880 },
      4: { f: 300, d: 0.45, w: 'sawtooth', g: 0.08, to: 70 }
    },
    'super-goose': {
      1: { f: 380, d: 0.12, w: 'square', g: 0.05, to: 760 },
      2: { f: 988, d: 0.07, w: 'square', g: 0.05, to: 1319 },
      3: { f: 280, d: 0.1, w: 'square', g: 0.06, to: 160 },
      4: { f: 520, d: 0.16, w: 'triangle', g: 0.07, to: 1040 },
      5: { seq: [[523.25, .12], [659.25, .12], [783.99, .12], [1046.5, .24]] },
      6: { f: 880, d: 0.14, w: 'triangle', g: 0.06, to: 1175 },
      7: { f: 360, d: 0.5, w: 'sawtooth', g: 0.08, to: 80 }
    },
    'voxel-runner': {
      1: { f: 1180, d: 0.09, w: 'triangle', g: 0.07, to: 1560 },
      2: { f: 420, d: 0.12, w: 'square', g: 0.05, to: 760 }
    }
  };

  function blip(ctx, spec, t) {
    var osc = ctx.createOscillator();
    var gain = ctx.createGain();
    osc.type = spec.w || 'square';
    osc.frequency.setValueAtTime(spec.f, t);
    if (spec.to) osc.frequency.exponentialRampToValueAtTime(spec.to, t + spec.d);
    gain.gain.setValueAtTime(spec.g, t);
    gain.gain.exponentialRampToValueAtTime(0.0005, t + spec.d);
    osc.connect(gain);
    gain.connect(ctx.destination);
    osc.start(t);
    osc.stop(t + spec.d + 0.02);
  }

  function playTone(id, game) {
    var ctx = ensureAudio();
    if (!ctx) return;
    if (ctx.state === 'suspended') ctx.resume();
    var t = ctx.currentTime;
    if (game === 'pacman' && PAC_TONES[id]) {
      var ps = PAC_TONES[id];
      if (ps.seq) {
        var at = t;
        for (var i = 0; i < ps.seq.length; i++) {
          blip(ctx, { f: ps.seq[i][0], d: ps.seq[i][1] * 0.92, w: 'square', g: 0.05 }, at);
          at += ps.seq[i][1];
        }
        return;
      }
      if (id === 1) {
        pacChomp ^= 1;
        blip(ctx, { f: pacChomp ? 225 : 305, d: ps.d, w: 'square', g: ps.g }, t);
        return;
      }
      blip(ctx, ps, t);
      return;
    }
    var gameSpecs = GAME_TONES[game];
    var gs = gameSpecs && gameSpecs[id];
    if (gs) {
      if (gs.seq) {
        var at2 = t;
        for (var j = 0; j < gs.seq.length; j++) {
          blip(ctx, { f: gs.seq[j][0], d: gs.seq[j][1] * 0.92, w: 'square', g: 0.05 }, at2);
          at2 += gs.seq[j][1];
        }
        return;
      }
      blip(ctx, gs, t);
      return;
    }
    var spec = TONES[id] || TONES[1];
    blip(ctx, { f: spec.f, d: spec.d, w: spec.w, g: spec.g,
      to: id === 3 ? spec.f * 1.5 : (id === 4 ? spec.f * 0.55 : 0) }, t);
  }

  function stop() {
    if (!handle) return;
    handle.running = false;
    if (handle.raf) cancelAnimationFrame(handle.raf);
    if (handle.onKeyDown) window.removeEventListener('keydown', handle.onKeyDown);
    if (handle.onKeyUp) window.removeEventListener('keyup', handle.onKeyUp);
    if (handle.onBlur) window.removeEventListener('blur', handle.onBlur);
    if (handle.cleanup) handle.cleanup();
    handle = null;
  }

  function addDpad(hnd, wrap) {
    var pad = document.createElement('div');
    pad.className = 'touch-pad';
    var defs = [
      ['up', '▲', 1 << 0], ['left', '◀', 1 << 2],
      ['right', '▶', 1 << 3], ['down', '▼', 1 << 1]
    ];
    var buttons = {};
    defs.forEach(function (d) {
      var b = document.createElement('button');
      b.type = 'button';
      b.className = 'touch-key ' + d[0];
      b.textContent = d[1];
      b.setAttribute('aria-label', d[0]);
      var bit = d[2];
      function down(ev) {
        if (ev && ev.preventDefault) ev.preventDefault();
        resumeAudio();
        if (!(hnd.held & bit)) hnd.pressed |= bit;
        hnd.held |= bit;
        b.classList.add('active');
      }
      function up(ev) {
        if (ev && ev.preventDefault) ev.preventDefault();
        hnd.held &= ~bit;
        b.classList.remove('active');
      }
      b.addEventListener('pointerdown', down);
      b.addEventListener('pointerup', up);
      b.addEventListener('pointerleave', up);
      b.addEventListener('pointercancel', up);
      b.addEventListener('touchstart', down, { passive: false });
      b.addEventListener('touchend', up, { passive: false });
      b.addEventListener('touchcancel', up, { passive: false });
      pad.appendChild(b);
      buttons[d[0]] = b;
    });
    wrap.appendChild(pad);
    hnd.cleanup = function () {
      if (pad.parentNode) pad.parentNode.removeChild(pad);
    };
  }

  function addSwipe(hnd, canvas) {
    var start = null;
    function begin(x, y) {
      resumeAudio();
      start = { x: x, y: y, bit: 0 };
    }
    function move(x, y) {
      if (!start) return;
      var dx = x - start.x, dy = y - start.y;
      if (Math.abs(dx) < 22 && Math.abs(dy) < 22) return;
      var bit;
      if (Math.abs(dx) > Math.abs(dy)) bit = dx > 0 ? (1 << 3) : (1 << 2);
      else bit = dy > 0 ? (1 << 1) : (1 << 0);
      if (start.bit) hnd.held &= ~start.bit;
      hnd.pressed |= bit;
      hnd.held |= bit;
      start = { x: x, y: y, bit: bit };
    }
    function end() {
      if (start && start.bit) hnd.held &= ~start.bit;
      start = null;
    }
    hnd.onTouchStart = function (ev) {
      if (ev.touches && ev.touches.length) begin(ev.touches[0].clientX, ev.touches[0].clientY);
    };
    hnd.onTouchMove = function (ev) {
      if (ev.touches && ev.touches.length) { ev.preventDefault(); move(ev.touches[0].clientX, ev.touches[0].clientY); }
    };
    hnd.onTouchEnd = function () { end(); };
    canvas.addEventListener('touchstart', hnd.onTouchStart, { passive: true });
    canvas.addEventListener('touchmove', hnd.onTouchMove, { passive: false });
    canvas.addEventListener('touchend', hnd.onTouchEnd, { passive: true });
    canvas.addEventListener('touchcancel', hnd.onTouchEnd, { passive: true });
    canvas.addEventListener('pointerdown', function (ev) {
      if (ev.pointerType === 'touch') return;
      begin(ev.clientX, ev.clientY);
    });
    canvas.addEventListener('pointermove', function (ev) {
      if (ev.pointerType === 'touch' || ev.buttons !== 1) return;
      move(ev.clientX, ev.clientY);
    });
    canvas.addEventListener('pointerup', function (ev) {
      if (ev.pointerType === 'touch') return;
      end();
    });
    var prevCleanup = hnd.cleanup;
    hnd.cleanup = function () {
      canvas.removeEventListener('touchstart', hnd.onTouchStart);
      canvas.removeEventListener('touchmove', hnd.onTouchMove);
      canvas.removeEventListener('touchend', hnd.onTouchEnd);
      canvas.removeEventListener('touchcancel', hnd.onTouchEnd);
      if (prevCleanup) prevCleanup();
    };
  }

  /* Modules that stream engine PCM (doom-cplus) expose cp_audio_ptr() and
   * cp_audio_frames(); each tick writes one interleaved stereo float block. */
  function startAudioStream(e) {
    var ctx = ensureAudio();
    if (!ctx || !ctx.createScriptProcessor) return null;
    var node = ctx.createScriptProcessor(2048, 0, 2);
    var queue = [], head = 0, qpos = 0;
    node.onaudioprocess = function (ev) {
      var L = ev.outputBuffer.getChannelData(0), R = ev.outputBuffer.getChannelData(1);
      var i = 0;
      while (i < L.length) {
        if (head >= queue.length) { L[i] = 0; R[i] = 0; i++; continue; }
        var blk = queue[head];
        var n = Math.min(blk.length / 2 - qpos, L.length - i);
        for (var k = 0; k < n; k++) {
          L[i + k] = blk[(qpos + k) * 2];
          R[i + k] = blk[(qpos + k) * 2 + 1];
        }
        qpos += n; i += n;
        if (qpos >= blk.length / 2) { head++; qpos = 0; }
      }
      if (head > 16) { queue = queue.slice(head); head = 0; }
    };
    node.connect(ctx.destination);
    return {
      push: function (block) { queue.push(block); if (queue.length > 240) queue.shift(); },
      stop: function () { try { node.disconnect(); } catch (err) {} }
    };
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
    if (typeof e.cp_wad_ptr === 'function') {
      var wadUrl = opts.wadUrl || new URL('wasm/doom1.wad', window.location.href).href;
      var resp = await fetch(wadUrl);
      if (!resp.ok) throw new Error('missing WAD ' + wadUrl + ' (HTTP ' + resp.status + ')');
      var wad = new Uint8Array(await resp.arrayBuffer());
      var wp = e.cp_wad_ptr();
      new Uint8Array(e.memory.buffer, wp, wad.length).set(wad);
      var rc = e.cp_load_wad(wad.length);
      if (rc !== 0) throw new Error('invalid WAD ' + wadUrl + ' (rc ' + rc + ')');
    }
    var w = e.cp_w(), h = e.cp_h();
    e.cp_init();
    canvas.width = w;
    canvas.height = h;
    canvas.style.aspectRatio = w + ' / ' + h;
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
      resumeAudio();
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

    /* pointer games (tic-tac-toe): hover + click in canvas pixel space */
    if (typeof e.cp_pointer === 'function') {
      var toCanvas = function (ev) {
        var r = canvas.getBoundingClientRect();
        var w = r.width || 1, h = r.height || 1;
        return [
          Math.round((ev.clientX - r.left) * canvas.width / w),
          Math.round((ev.clientY - r.top) * canvas.height / h)
        ];
      };
      hnd.onCanvasPointerMove = function (ev) {
        if (ev.pointerType === 'touch') return;
        var p = toCanvas(ev);
        e.cp_pointer(p[0], p[1], 0);
      };
      hnd.onCanvasPointerLeave = function () { e.cp_pointer(-1, -1, 0); };
      hnd.onCanvasPointerDown = function (ev) {
        if (ev.button !== undefined && ev.button !== 0) return;
        ev.preventDefault();
        resumeAudio();
        var p = toCanvas(ev);
        e.cp_pointer(p[0], p[1], 1);
        if (canvas.focus) canvas.focus();
      };
      canvas.style.touchAction = 'none';
      canvas.style.cursor = 'pointer';
      canvas.addEventListener('pointermove', hnd.onCanvasPointerMove);
      canvas.addEventListener('pointerleave', hnd.onCanvasPointerLeave);
      canvas.addEventListener('pointerdown', hnd.onCanvasPointerDown);
      hnd.pointer = true;
      var prevPointerCleanup = hnd.cleanup;
      hnd.cleanup = function () {
        canvas.removeEventListener('pointermove', hnd.onCanvasPointerMove);
        canvas.removeEventListener('pointerleave', hnd.onCanvasPointerLeave);
        canvas.removeEventListener('pointerdown', hnd.onCanvasPointerDown);
        if (prevPointerCleanup) prevPointerCleanup();
      };
    }

    var audioStream = typeof e.cp_audio_ptr === 'function' ? startAudioStream(e) : null;
    hnd.lastTic = audioStream && e.cp_tic ? e.cp_tic() : 0;
    if (!hnd.pointer) {
      if (canvas.parentNode) addDpad(hnd, canvas.parentNode);
      addSwipe(hnd, canvas);
    }
    var prevCleanup = hnd.cleanup;
    hnd.cleanup = function () {
      if (audioStream) audioStream.stop();
      if (prevCleanup) prevCleanup();
    };

    function tick(now) {
      if (!hnd.running) return;
      var dt = (now - hnd.lastT) / 1000;
      hnd.lastT = now;
      if (dt > 0.1) dt = 0.1;
      if (dt < 0) dt = 0;
      e.cp_frame(dt, hnd.held, hnd.pressed);
      hnd.pressed = 0;
      if (audioStream) {
        var tic = e.cp_tic ? e.cp_tic() : 0;
        if (tic !== hnd.lastTic) {
          hnd.lastTic = tic;
          var frames = e.cp_audio_frames();
          var block = new Float32Array(frames * 2);
          block.set(new Float32Array(e.memory.buffer, e.cp_audio_ptr(), frames * 2));
          audioStream.push(block);
        }
      }
      if (typeof e.cp_sound === 'function') {
        var s = e.cp_sound();
        if (s) playTone(s, name);
      }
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
        if (opts.onStats) opts.onStats({ fps: hnd.fps, frames: hnd.frames, extra: e.cp_boids ? e.cp_boids() : 0, autopilot: e.cp_autopilot ? e.cp_autopilot() : 0, mode: e.cp_mode ? e.cp_mode() : -1, speed: e.cp_speed ? e.cp_speed() : 0 });
      }
      hnd.raf = requestAnimationFrame(tick);
    }
    hnd.raf = requestAnimationFrame(tick);
    return hnd;
  }

  window.CPGame = { start: start, stop: stop, current: function () { return handle; } };
})();
