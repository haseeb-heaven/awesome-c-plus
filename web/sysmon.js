/*
 * sysmon.js — live TUI view for the sysmon wasm module (apps/sysmon).
 *
 * sysmon.wasm exports the regular CLI shim, so `sysmon --once`,
 * `--ansi-dump` and `--test` run inside web/term.js. It also exports the
 * frame API added by apps/sysmon/wasm/sysmon_wasm.c (cp_tui_open,
 * cp_tui_frame, cp_tui_key), which drives the same SysmonView::draw()/MonState::handle_key()
 * code as the native interactive mode. The wasm sandbox has no kernel, so the
 * telemetry probe reports a simulated 4-core machine (see SystemProbe's
 * __wasm32__ branch in apps/sysmon/src/sysmon.cp) and the numbers move as the
 * page samples it.
 */
(function () {
  'use strict';

  var handle = null;
  var decoder = new TextDecoder();

  function decodeB64(b64) {
    var bin = atob(b64);
    var out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  var KEYMAP = {
    ArrowUp: 1001, ArrowDown: 1002, Home: 1003, End: 1004,
    PageUp: 1005, PageDown: 1006, Escape: 1007
  };

  async function mount(body, opts) {
    stop();
    var b64 = (window.CP_WASM_B64 || {})['sysmon'];
    if (!b64) throw new Error('missing wasm bundle entry for sysmon');
    var module = await WebAssembly.compile(decodeB64(b64));
    var inst = await WebAssembly.instantiate(module, {
      env: { now_ms: function () { return performance.now(); } }
    });
    var e = inst.exports;
    var cols = (opts && opts.cols) || 96;
    var rows = (opts && opts.rows) || 28;

    var wrap = document.createElement('div');
    wrap.className = 'sysmon';
    var keys = document.createElement('div');
    keys.className = 'sysmon-keys';
    keys.innerHTML =
      '<span class="key"><kbd>t</kbd>theme</span>' +
      '<span class="key"><kbd>m</kbd><kbd>c</kbd><kbd>i</kbd>sort MEM / CPU / PID</span>' +
      '<span class="key"><kbd>↑</kbd><kbd>↓</kbd>select process</span>' +
      '<span class="key"><kbd>p</kbd>pause</span>' +
      '<span class="key"><kbd>+</kbd><kbd>-</kbd>sample rate</span>' +
      '<span class="key"><kbd>r</kbd>resample</span>';
    wrap.appendChild(keys);
    var stage = document.createElement('div');
    stage.className = 'term sysmon-term';
    var screen = document.createElement('pre');
    screen.className = 'term-out sysmon-screen';
    screen.tabIndex = 0;
    screen.setAttribute('aria-label', 'sysmon live terminal');
    stage.appendChild(screen);
    wrap.appendChild(stage);
    body.appendChild(wrap);

    if (!e.cp_tui_open(cols, rows)) throw new Error('sysmon: could not allocate the TUI canvas');

    function draw() {
      e.shim_out_clear();
      e.cp_tui_frame(0);
      var out = decoder.decode(new Uint8Array(e.memory.buffer, e.shim_out_ptr(), e.shim_out_len()));
      screen.textContent = '';
      if (out.indexOf('\x1b') >= 0) {
        var ansi = document.createElement('div');
        ansi.className = 'term-ansi';
        ansi.appendChild(window.CPAnsi.render(out));
        screen.appendChild(ansi);
      } else {
        screen.textContent = out;
      }
    }

    function onKey(ev) {
      var key = ev.key;
      if (key === 'Tab') return;
      if (key.length === 1) {
        var ch = key.charCodeAt(0);
        if (ch >= 0x20 && ch < 0x7f) {
          e.cp_tui_key(ch);
          ev.preventDefault();
          draw();
          return;
        }
      }
      if (KEYMAP[key] !== undefined) {
        e.cp_tui_key(KEYMAP[key]);
        ev.preventDefault();
        draw();
      }
    }
    screen.addEventListener('keydown', onKey);

    var timer = setInterval(function () {
      try { draw(); } catch (err) { clearInterval(timer); }
    }, 500);
    draw();
    screen.focus();

    handle = {
      wasm: e,
      screen: screen,
      draw: draw,
      key: function (key) {
        if (typeof key === 'string') e.cp_tui_key(key.charCodeAt(0));
        else e.cp_tui_key(key);
        draw();
      },
      stop: function () {
        clearInterval(timer);
        screen.removeEventListener('keydown', onKey);
        e.cp_tui_close();
      }
    };
    return handle;
  }

  function stop() {
    if (handle) {
      try { handle.stop(); } catch (err) {}
      handle = null;
    }
  }

  window.CPSysmon = {
    mount: mount,
    stop: stop,
    current: function () { return handle; }
  };
})();
