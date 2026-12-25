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
      var span = document.createElement('span');
      if (cls) span.className = cls;
      span.textContent = text;
      outEl.appendChild(span);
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

  window.CPTerm = { mount: mount, exec: exec };
})();
