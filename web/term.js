/*
 * term.js — terminal harness for the C+ WebAssembly CLI apps.
 *
 * Each app .wasm was built from the same Modern C+ source as its native
 * binary (c+ --emit-c -> clang --target=wasm32). The shim in web/wasm_shim
 * captures stdout/stderr in wasm memory and exposes a tiny in-memory file
 * system, so every command line typed below is parsed by the real app's
 * main(argc, argv): its output is whatever the app printed.
 *
 *   shim_reset()                      clear output, files, heap
 *   shim_vfs_put(path, data, len)     drop input files
 *   shim_set_argv(buf, len)           NUL-separated argv
 *   shim_set_stdin(buf, len)          feed the app's stdin
 *   shim_run()                        call main(), returns its exit code
 *   shim_out_ptr/len, shim_err_ptr/len, shim_vfs_name/ptr/len
 */
(function () {
  'use strict';

  var modules = {};
  var encoder = new TextEncoder();
  var decoder = new TextDecoder();

  function decode(b64) {
    var bin = atob(b64);
    var out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }
  async function getModule(name) {
    if (!modules[name]) {
      var b64 = (window.CP_WASM_B64 || {})[name];
      if (!b64) throw new Error('missing wasm bundle entry for ' + name);
      modules[name] = await WebAssembly.compile(decode(b64));
    }
    return modules[name];
  }

  function splitArgs(line) {
    var args = [], cur = '', quote = null;
    for (var i = 0; i < line.length; i++) {
      var c = line[i];
      if (quote) {
        if (c === quote) quote = null;
        else cur += c;
      } else if (c === '"' || c === "'") {
        quote = c;
      } else if (/\s/.test(c)) {
        if (cur) { args.push(cur); cur = ''; }
      } else cur += c;
    }
    if (cur) args.push(cur);
    return args;
  }
  function cstr(mem, ptr) {
    if (!ptr) return '';
    var bytes = new Uint8Array(mem, ptr, 256);
    var end = 0;
    while (end < bytes.length && bytes[end]) end++;
    return decoder.decode(bytes.subarray(0, end));
  }

  /* ANSI screen: renders captured output that carries SGR colours and/or
   * cursor addressing (devbox/sysbench colour reports, sysmon --ansi-dump)
   * into a grid of styled rows instead of leaking raw escape codes. */
  var ANSI_BASIC = ['#000000', '#aa0000', '#00aa00', '#aa5500', '#0000aa', '#aa00aa',
    '#00aaaa', '#aaaaaa', '#555555', '#ff5555', '#55ff55', '#ffff55',
    '#5555ff', '#ff55ff', '#55ffff', '#ffffff'];
  function ansiColor(idx) {
    if (idx < 16) return ANSI_BASIC[idx < 0 ? 0 : idx];
    if (idx < 232) {
      var n = idx - 16;
      var r = Math.floor(n / 36), g = Math.floor((n % 36) / 6), b = n % 6;
      var v = [0, 95, 135, 175, 215, 255];
      return 'rgb(' + v[r] + ',' + v[g] + ',' + v[b] + ')';
    }
    var g2 = 8 + (idx - 232) * 10;
    return 'rgb(' + g2 + ',' + g2 + ',' + g2 + ')';
  }
  function ansiApplySgr(st, params) {
    var ps = (params === '' ? '0' : params).split(';').map(function (x) { return parseInt(x, 10) || 0; });
    for (var k = 0; k < ps.length; k++) {
      var v = ps[k];
      if (v === 0) { st.fg = null; st.bg = null; st.bold = false; }
      else if (v === 1) st.bold = true;
      else if (v === 22) st.bold = false;
      else if (v >= 30 && v <= 37) st.fg = ansiColor(v - 30);
      else if (v >= 90 && v <= 97) st.fg = ansiColor(v - 90 + 8);
      else if (v >= 40 && v <= 47) st.bg = ansiColor(v - 40);
      else if (v >= 100 && v <= 107) st.bg = ansiColor(v - 100 + 8);
      else if (v === 39) st.fg = null;
      else if (v === 49) st.bg = null;
      else if (v === 38 && ps[k + 1] === 2) {
        st.fg = 'rgb(' + ps[k + 2] + ',' + ps[k + 3] + ',' + ps[k + 4] + ')'; k += 4;
      } else if (v === 48 && ps[k + 1] === 2) {
        st.bg = 'rgb(' + ps[k + 2] + ',' + ps[k + 3] + ',' + ps[k + 4] + ')'; k += 4;
      } else if (v === 38 && ps[k + 1] === 5) { st.fg = ansiColor(ps[k + 2]); k += 2; }
      else if (v === 48 && ps[k + 1] === 5) { st.bg = ansiColor(ps[k + 2]); k += 2; }
      else if (v === 2) st.bold = false;
    }
  }
  function ansiRender(text) {
    var rows = [];
    function row(r) { while (rows.length <= r) rows.push([]); return rows[r]; }
    var r = 0, c = 0;
    var st = { fg: null, bg: null, bold: false };
    var i = 0;
    while (i < text.length) {
      var ch = text[i];
      if (ch === '\x1b') {
        var next = text[i + 1];
        if (next === '[') {
          var j = i + 2;
          while (j < text.length && text.charCodeAt(j) < 0x40) j++;
          var params = text.slice(i + 2, j);
          var final = text[j] || '';
          if (final === 'H' || final === 'f') {
            var ps = params.split(';');
            var nr = parseInt(ps[0] || '1', 10) - 1;
            var nc = parseInt(ps[1] || '1', 10) - 1;
            if (nr >= 0) r = nr;
            if (nc >= 0) c = nc;
          } else if (final === 'm') {
            ansiApplySgr(st, params);
          } else if (final === 'J') {
            rows = []; r = 0; c = 0;
          }
          i = j + 1;
          continue;
        }
        if (next === ']') { // OSC ... BEL/ST
          var k = i + 2;
          while (k < text.length && text[k] !== '\x07' && !(text[k] === '\x1b' && text[k + 1] === '\\')) k++;
          i = k + 1;
          continue;
        }
        i += 2;
        continue;
      }
      if (ch === '\n') { r++; c = 0; i++; continue; }
      if (ch === '\r') { c = 0; i++; continue; }
      if (ch === '\t') { c = (Math.floor(c / 8) + 1) * 8; i++; continue; }
      var cp = text.codePointAt(i);
      var width = cp > 0xffff ? 2 : 1;
      row(r)[c] = { ch: text.slice(i, i + width), fg: st.fg, bg: st.bg, bold: st.bold };
      c++;
      i += width;
    }
    var frag = document.createDocumentFragment();
    for (var y = 0; y < rows.length; y++) {
      var line = document.createElement('div');
      line.className = 'ansi-row';
      var cells = rows[y];
      var run = '', runStyle = null, runFg = null, runBg = null, runBold = false;
      function flush() {
        if (!run) return;
        var span = document.createElement('span');
        span.textContent = run;
        if (runFg) span.style.color = runFg;
        if (runBg) span.style.backgroundColor = runBg;
        if (runBold) span.style.fontWeight = '600';
        line.appendChild(span);
        run = '';
      }
      for (var x = 0; x < cells.length; x++) {
        var cell = cells[x];
        var chx = cell ? cell.ch : ' ';
        var fg = cell ? cell.fg : null, bg = cell ? cell.bg : null, bold = cell ? cell.bold : false;
        if (run && (fg !== runFg || bg !== runBg || bold !== runBold)) flush();
        runFg = fg; runBg = bg; runBold = bold;
        run += chx;
      }
      flush();
      frag.appendChild(line);
    }
    return frag;
  }
  function files(obj) {
    var out = {};
    for (var i = 0; i < obj.length; i++) { var p = cstr(obj[i].mem, obj[i].ptr); if (p) out[p] = obj[i].val; }
    return out;
  }

  async function exec(name, filesMap, argv, stdinText) {
    var module = await getModule(name);
    var inst = await WebAssembly.instantiate(module, { env: { now_ms: function () { return performance.now(); } } });
    var e = inst.exports;
    var mem = function () { return new Uint8Array(e.memory.buffer); };
    e.shim_reset();
    var scratch = e.shim_scratch();
    var pathBuf = scratch, dataBuf = scratch + 2048, argBuf = scratch + 256 * 1024, inBuf = scratch + 512 * 1024;

    for (var path in filesMap) {
      if (!Object.prototype.hasOwnProperty.call(filesMap, path)) continue;
      var pb = encoder.encode(path + '\0');
      if (pb.length > 2000) continue;
      mem().set(pb, pathBuf);
      var db = encoder.encode(filesMap[path]);
      if (db.length > 250 * 1024) continue;
      mem().set(db, dataBuf);
      e.shim_vfs_put(pathBuf, dataBuf, db.length);
    }
    var ab = encoder.encode(argv.join('\0') + '\0');
    mem().set(ab, argBuf);
    e.shim_set_argv(argBuf, ab.length);
    if (stdinText) {
      var sb = encoder.encode(stdinText);
      mem().set(sb, inBuf);
      e.shim_set_stdin(inBuf, sb.length);
    }
    var rc = 0, trap = '';
    try { rc = e.shim_run(0, 0); }
    catch (err) { trap = String(err && err.message || err); }
    var out = decoder.decode(mem().slice(e.shim_out_ptr(), e.shim_out_ptr() + e.shim_out_len()));
    var errText = decoder.decode(mem().slice(e.shim_err_ptr(), e.shim_err_ptr() + e.shim_err_len()));
    // drain the virtual file system back to JS so state survives between commands
    var drained = [];
    var count = e.shim_vfs_count();
    for (var i = 0; i < count; i++) {
      var np = e.shim_vfs_name(i);
      if (!np) continue;
      var nm = cstr(e.memory.buffer, np);
      var dp = e.shim_vfs_ptr(np);
      var len = e.shim_vfs_len(np);
      if (dp && len >= 0) drained.push({
        mem: e.memory.buffer, ptr: np,
        val: decoder.decode(new Uint8Array(e.memory.buffer, dp, len))
      });
    }
    for (var k in filesMap) delete filesMap[k];
    var back = files(drained);
    for (var p2 in back) filesMap[p2] = back[p2];
    return { rc: rc, out: out, err: errText, trap: trap };
  }

  function mount(container, spec) {
    container.innerHTML = '';
    var term = document.createElement('div');
    term.className = 'term';
    term.innerHTML =
      '<div class="term-bar"><span class="term-dots"><i></i><i></i><i></i></span>' +
      '<span class="term-title"></span><span class="term-tag">wasm32 · freestanding clang</span></div>' +
      '<pre class="term-out" tabindex="0"></pre>' +
      '<form class="term-line"><span class="term-prompt"></span>' +
      '<input class="term-input" type="text" spellcheck="false" autocomplete="off" ' +
      'aria-label="command"></form>' +
      '<details class="term-stdin"><summary>stdin (sent to the app on each run)</summary>' +
      '<textarea class="term-stdin-box" spellcheck="false" placeholder="optional stdin text"></textarea></details>';
    container.appendChild(term);

    var outEl = term.querySelector('.term-out');
    var form = term.querySelector('.term-line');
    var input = term.querySelector('.term-input');
    var promptEl = term.querySelector('.term-prompt');
    var stdinBox = term.querySelector('.term-stdin-box');
    term.querySelector('.term-title').textContent = spec.wasm + '.wasm';
    promptEl.textContent = spec.wasm + ' $';

    var state = { files: {}, history: [], hindex: -1, busy: false };
    for (var k in spec.files || {}) state.files[k] = spec.files[k];

    function write(text, cls) {
      if (text.indexOf('\x1b') >= 0) {
        var wrap = document.createElement('div');
        wrap.className = 'term-ansi' + (cls ? ' ' + cls : '');
        wrap.appendChild(ansiRender(text));
        outEl.appendChild(wrap);
      } else {
        var span = document.createElement('span');
        if (cls) span.className = cls;
        span.textContent = text;
        outEl.appendChild(span);
      }
      outEl.scrollTop = outEl.scrollHeight;
    }
    if (spec.welcome) write(spec.welcome + '\n', 'dim');

    async function runLine(line) {
      line = line.trim();
      if (!line) return;
      write(promptEl.textContent + ' ' + line + '\n', 'cmd');
      var args = splitArgs(line);
      var head = args[0];
      if (head === 'help') {
        write((spec.help || 'Type a command from the examples above.') + '\n', 'dim');
        return;
      }
      if (head === 'clear') { outEl.textContent = ''; return; }
      if (head === 'ls') {
        var names = Object.keys(state.files);
        write(names.length ? names.join('\n') + '\n' : '(no files)\n', 'dim');
        return;
      }
      if (head === 'cat' && args[1]) {
        if (state.files[args[1]] === undefined) write('cat: ' + args[1] + ': no such file\n', 'err');
        else write(state.files[args[1]] + '\n');
        return;
      }
      state.busy = true;
      try {
        var r = await exec(spec.wasm, state.files, args, stdinBox.value);
        if (r.out) write(r.out, '');
        if (r.err) write(r.err, 'err');
        if (r.trap) write('[' + spec.wasm + ' exited the freestanding runtime: ' + r.trap + ']\n', 'dim');
        write('[exit ' + r.rc + ']\n', 'dim');
      } catch (err) {
        write('error: ' + (err && err.message || err) + '\n', 'err');
      }
      state.busy = false;
      input.focus();
    }

    form.addEventListener('submit', function (ev) {
      ev.preventDefault();
      if (state.busy) return;
      var line = input.value;
      input.value = '';
      if (line.trim()) { state.history.push(line); state.hindex = state.history.length; }
      runLine(line);
    });
    input.addEventListener('keydown', function (ev) {
      if (ev.key === 'ArrowUp' && state.hindex > 0) {
        state.hindex--; input.value = state.history[state.hindex]; ev.preventDefault();
      } else if (ev.key === 'ArrowDown') {
        if (state.hindex < state.history.length - 1) { state.hindex++; input.value = state.history[state.hindex]; }
        else { state.hindex = state.history.length; input.value = ''; }
        ev.preventDefault();
      }
    });
    input.focus();
    return { run: runLine, files: state.files, focus: function () { input.focus(); } };
  }

  window.CPAnsi = { render: ansiRender };
  window.CPTerm = { mount: mount, exec: exec };
})();
