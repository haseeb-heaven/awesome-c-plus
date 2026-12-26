/*
 * cody.js — browser harness for the Cody code-editor wasm module.
 *
 * The C+ editor core (apps/cody/src/cody_engine.hp: piece-table document,
 * undo/redo, find & replace with regex, syntax highlighting, line operations,
 * indent detection, bracket matching) is compiled to web/wasm/cody.wasm by
 * web/build-wasm.sh. This file owns the editor chrome (tabs, find bar, status
 * bar, caret and selection) and drives the exported cp_* entry points: the
 * core renders the visible rows (text + one highlight style per cell) and the
 * page paints them on a canvas, sending typing, editing and find back in.
 */
(function () {
  'use strict';

  var STYLE_COLORS = ['#d6dcf0', '#c678dd', '#98c379', '#6e788c', '#d19a66', '#61afef', '#e5c07b', '#f0cd82'];
  var BG = '#1e2028';
  var GUTTER_BG = '#191b22';
  var CUR_LINE = '#262a34';
  var SEL_BG = '#3a5278';
  var MATCH_BG = '#5a4a1a';
  var BRACKET_BG = '#33506b';
  var TAB_WIDTH = 4;

  var SAMPLES = [
    {
      name: 'hello.cp',
      path: '/samples/hello.cp',
      text: '/* hello.cp — a small C+ program */\n#include <stdio.h>\n\n#define MAX_ITEMS 64\n\ntypedef struct {\n    char name[32];\n    int count;\n} Item;\n\nstatic int total(const Item *items, int n) {\n    int sum = 0;\n    for (int i = 0; i < n; i++) sum += items[i].count;\n    return sum;\n}\n\nint main(void) {\n    Item items[MAX_ITEMS];\n    int n = 0;\n    // fill a few items\n    for (int i = 0; i < 5; i++) {\n        items[i].count = i * 3 + 1;\n        n++;\n    }\n    printf("total = %d\\n", total(items, n));\n    return 0;\n}\n'
    },
    {
      name: 'util.py',
      path: '/samples/util.py',
      text: '"""Small helpers used by the Cody browser demo."""\n\n\nclass Buffer:\n    def __init__(self, text=""):\n        self.lines = text.splitlines()\n\n    def find(self, needle):\n        hits = []\n        for i, line in enumerate(self.lines):\n            if needle in line:\n                hits.append((i + 1, line.index(needle)))\n        return hits\n\n\ndef word_count(text):\n    return len(text.split())\n\n\nif __name__ == "__main__":\n    buf = Buffer("alpha beta\\nbeta gamma\\n")\n    print(buf.find("beta"))\n'
    },
    {
      name: 'app.js',
      path: '/samples/app.js',
      text: '// tiny event bus used by the demo page\nconst listeners = new Map();\n\nexport function on(name, fn) {\n  const list = listeners.get(name) || [];\n  list.push(fn);\n  listeners.set(name, list);\n  return () => off(name, fn);\n}\n\nexport function off(name, fn) {\n  const list = listeners.get(name) || [];\n  listeners.set(name, list.filter((f) => f !== fn));\n}\n\nexport function emit(name, payload) {\n  for (const fn of listeners.get(name) || []) fn(payload);\n}\n'
    },
    {
      name: 'data.json',
      path: '/samples/data.json',
      text: '{\n  "name": "cody",\n  "language": "C+",\n  "tabs": ["hello.cp", "util.py", "app.js"],\n  "features": ["find", "regex", "line ops", "brackets"],\n  "version": 1\n}\n'
    },
    {
      name: 'welcome.md',
      path: '/samples/welcome.md',
      text: '# Cody — a code editor in Modern C+\n\nA piece-table document, grouped undo, regex find & replace, line\noperations, syntax highlighting for six languages, indent detection\nand bracket matching — the same core as the native SDL3 editor.\n\n## Try it\n\n- type in the canvas\n- `Ctrl+F` / the Find box: search, `.*` for regex\n- `Cmd+/` (or Comment): toggle line comment\n- the tab bar opens more files and a new empty buffer\n'
    }
  ];

  var handle = null;

  function decodeB64(b64) {
    var bin = atob(b64);
    var out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  function el(tag, cls, text) {
    var n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined) n.textContent = text;
    return n;
  }

  function cstr(e, ptr) {
    if (!ptr) return '';
    var mem = new Uint8Array(e.memory.buffer);
    var end = ptr;
    while (mem[end]) end++;
    return new TextDecoder().decode(mem.slice(ptr, end));
  }

  async function mount(body, opts) {
    stop();
    opts = opts || {};
    var b64 = (window.CP_WASM_B64 || {})['cody'];
    if (!b64) throw new Error('missing wasm bundle entry for cody');
    var mod = await WebAssembly.instantiate(decodeB64(b64), {
      env: { now_ms: function () { return performance.now(); } }
    });
    var e = mod.instance.exports;
    e.cp_init();

    var enc = new TextEncoder();
    var dec = new TextDecoder();

    var S = {
      e: e,
      docs: [],
      cur: 0,
      cols: 80,
      rows: 20,
      charW: 8,
      lineH: 20,
      gutter: 46,
      dpr: 1,
      find: { total: 0, index: 0, matchPos: -1, matchLen: 0 }
    };

    /* ------------------------------------------------------------ DOM */

    var root = el('div', 'cody');
    var tabbar = el('div', 'cody-tabs');
    var bar = el('div', 'cody-bar');
    var findInput = el('input', 'cody-find');
    findInput.type = 'search';
    findInput.placeholder = 'Find in file…';
    findInput.setAttribute('aria-label', 'Find');
    var reBtn = el('button', 'cody-btn cody-re', '.*');
    reBtn.type = 'button';
    reBtn.title = 'Regex search';
    var caseBtn = el('button', 'cody-btn cody-case active', 'Aa');
    caseBtn.type = 'button';
    caseBtn.title = 'Ignore case';
    var prevBtn = el('button', 'cody-btn cody-prev', 'Prev');
    prevBtn.type = 'button';
    var nextBtn = el('button', 'cody-btn cody-next', 'Next');
    nextBtn.type = 'button';
    var countEl = el('span', 'cody-count', '0 of 0');
    var replInput = el('input', 'cody-repl');
    replInput.placeholder = 'Replace…';
    replInput.setAttribute('aria-label', 'Replace');
    var replBtn = el('button', 'cody-btn cody-replace', 'Replace');
    replBtn.type = 'button';
    var replAllBtn = el('button', 'cody-btn cody-replace-all', 'All');
    replAllBtn.type = 'button';
    var commentBtn = el('button', 'cody-btn cody-comment', 'Comment');
    commentBtn.type = 'button';
    var undoBtn = el('button', 'cody-btn cody-undo', 'Undo');
    undoBtn.type = 'button';
    [findInput, reBtn, caseBtn, prevBtn, nextBtn, countEl, replInput, replBtn, replAllBtn, commentBtn, undoBtn].forEach(function (n) {
      bar.appendChild(n);
    });

    var stage = el('div', 'cody-stage');
    var canvas = el('canvas', 'cody-canvas');
    canvas.tabIndex = 0;
    stage.appendChild(canvas);
    var status = el('div', 'cody-status', '');
    var input = el('textarea', 'cody-input');
    input.setAttribute('aria-label', 'Editor input');
    input.setAttribute('autocapitalize', 'off');
    input.setAttribute('autocorrect', 'off');
    input.spellcheck = false;

    root.appendChild(tabbar);
    root.appendChild(bar);
    root.appendChild(stage);
    root.appendChild(status);
    root.appendChild(input);
    body.appendChild(root);

    var ctx = canvas.getContext('2d');

    /* -------------------------------------------------------- helpers */

    function allocStr(str) {
      var bytes = enc.encode(str);
      var p = e.cp_alloc(bytes.length + 1);
      new Uint8Array(e.memory.buffer, p, bytes.length).set(bytes);
      new Uint8Array(e.memory.buffer, p + bytes.length, 1)[0] = 0;
      return { ptr: p, len: bytes.length };
    }

    function freeStr(a) { e.cp_free(a.ptr); }

    function curDoc() { return S.docs[S.cur] || null; }

    function docText(d) {
      var len = e.cp_doc_len(d.idx);
      var p = e.cp_text_ptr(d.idx);
      return dec.decode(new Uint8Array(e.memory.buffer, p, len));
    }

    function lineColOf(d, pos) {
      var line = e.cp_line_of(d.idx, pos);
      var ls = e.cp_line_start(d.idx, line);
      var le = e.cp_line_end(d.idx, line);
      var tmp = e.cp_alloc(le - ls + 2);
      var n = e.cp_line_text(d.idx, line, tmp, le - ls + 1);
      var bytes = new Uint8Array(e.memory.buffer, tmp, n);
      var off = pos - ls;
      var col = 0;
      for (var i = 0; i < off && i < n; i++) col += bytes[i] === 9 ? (TAB_WIDTH - (col % TAB_WIDTH)) : 1;
      e.cp_free(tmp);
      return { line: line, col: col, byte: off };
    }

    function byteAtCol(d, line, col) {
      var ls = e.cp_line_start(d.idx, line);
      var le = e.cp_line_end(d.idx, line);
      var tmp = e.cp_alloc(le - ls + 2);
      var n = e.cp_line_text(d.idx, line, tmp, le - ls + 1);
      var bytes = new Uint8Array(e.memory.buffer, tmp, n);
      var c = 0, i = 0;
      while (i < n && c < col) {
        var w = bytes[i] === 9 ? (TAB_WIDTH - (c % TAB_WIDTH)) : 1;
        c += w;
        i++;
      }
      e.cp_free(tmp);
      return ls + i;
    }

    function docStats(d) {
      var out = e.cp_alloc(16);
      e.cp_stats(d.idx, out);
      var a = new Int32Array(e.memory.buffer, out, 3);
      var r = { lines: a[0], words: a[1], chars: a[2] };
      e.cp_free(out);
      return r;
    }

    function docIndent(d) {
      var out = e.cp_alloc(16);
      e.cp_indent(d.idx, out);
      var a = new Int32Array(e.memory.buffer, out, 2);
      var r = { tabs: a[0], width: a[1] };
      e.cp_free(out);
      return r;
    }

    function versionOf(d) { return e.cp_doc_version(d.idx); }

    /* ----------------------------------------------------- open docs */

    function openSample(sample, focus) {
      for (var i = 0; i < S.docs.length; i++) {
        if (S.docs[i].path === sample.path) { if (focus !== false) selectTab(i); return i; }
      }
      var t = allocStr(sample.text);
      var p = allocStr(sample.path);
      var idx = e.cp_open_doc(p.ptr, t.ptr, t.len);
      freeStr(t);
      freeStr(p);
      if (idx < 0) return -1;
      S.docs.push({ idx: idx, name: sample.name, path: sample.path, cursor: 0, anchor: 0, top: 0 });
      if (focus !== false) selectTab(S.docs.length - 1);
      return S.docs.length - 1;
    }

    function newDoc() {
      var name = 'untitled-' + (S.docs.length + 1) + '.txt';
      var p = allocStr('');
      var path = allocStr(name);
      var idx = e.cp_open_doc(path.ptr, p.ptr, 0);
      freeStr(p);
      freeStr(path);
      S.docs.push({ idx: idx, name: name, path: name, cursor: 0, anchor: 0, top: 0 });
      selectTab(S.docs.length - 1);
    }

    function selectTab(i) {
      if (i < 0 || i >= S.docs.length) return;
      S.cur = i;
      S.find.total = 0; S.find.index = 0; S.find.matchPos = -1; S.find.matchLen = 0;
      syncTabs();
      refreshFind(false);
      draw();
      focusInput();
    }

    function syncTabs() {
      tabbar.textContent = '';
      S.docs.forEach(function (d, i) {
        var b = el('button', 'cody-tab' + (i === S.cur ? ' active' : ''), d.name);
        b.type = 'button';
        b.setAttribute('data-i', String(i));
        b.addEventListener('click', function () { selectTab(i); });
        tabbar.appendChild(b);
      });
      var add = el('button', 'cody-btn cody-new', '+ New');
      add.type = 'button';
      add.addEventListener('click', function () { newDoc(); });
      tabbar.appendChild(add);
      SAMPLES.forEach(function (s) {
        var open = S.docs.some(function (d) { return d.path === s.path; });
        if (open) return;
        var b = el('button', 'cody-btn cody-sample', '+ ' + s.name);
        b.type = 'button';
        b.addEventListener('click', function () { openSample(s); });
        tabbar.appendChild(b);
      });
    }

    /* ------------------------------------------------------- rendering */

    function layout() {
      var w = stage.clientWidth || 880;
      S.charW = 8.4;
      S.lineH = 20;
      S.gutter = 46;
      var avail = w - S.gutter - 12;
      S.cols = Math.max(20, Math.floor(avail / S.charW));
      S.rows = 16;
      S.dpr = window.devicePixelRatio || 1;
      var cssW = S.gutter + S.cols * S.charW + 12;
      var cssH = S.rows * S.lineH + 8;
      canvas.style.width = cssW + 'px';
      canvas.style.height = cssH + 'px';
      canvas.width = Math.round(cssW * S.dpr);
      canvas.height = Math.round(cssH * S.dpr);
      ctx.setTransform(S.dpr, 0, 0, S.dpr, 0, 0);
      ctx.font = '13px "SF Mono", "JetBrains Mono", Menlo, Consolas, monospace';
      ctx.textBaseline = 'middle';
    }

    function bracketPair(d) {
      var out = e.cp_alloc(16);
      var ok = e.cp_bracket(d.idx, d.cursor, out);
      var a = new Int32Array(e.memory.buffer, out, 2);
      var r = { open: a[0], close: a[1] };
      e.cp_free(out);
      return ok ? r : null;
    }

    function draw() {
      var d = curDoc();
      var W = S.gutter + S.cols * S.charW + 12;
      var H = S.rows * S.lineH + 8;
      ctx.fillStyle = BG;
      ctx.fillRect(0, 0, W, H);
      if (!d) return;
      var cols = S.cols, rows = S.rows;
      var tptr = e.cp_alloc(rows * cols);
      var sptr = e.cp_alloc(rows * cols);
      e.cp_render(d.idx, d.top, rows, cols, tptr, sptr);
      var text = new Uint8Array(e.memory.buffer, tptr, rows * cols);
      var styles = new Uint8Array(e.memory.buffer, sptr, rows * cols);

      var cur = lineColOf(d, d.cursor);
      var anc = lineColOf(d, d.anchor);
      var selLo = d.anchor <= d.cursor ? anc : cur;
      var selHi = d.anchor <= d.cursor ? cur : anc;
      var br = bracketPair(d);
      var fm = S.find.matchPos >= 0 ? { pos: S.find.matchPos, len: S.find.matchLen } : null;

      ctx.fillStyle = GUTTER_BG;
      ctx.fillRect(0, 0, S.gutter, H);

      var lineTops = {};
      for (var r = 0; r < rows; r++) {
        var y = r * S.lineH + 4;
        var line = d.top + r;
        if (line >= e.cp_line_count(d.idx)) continue;
        if (line === cur.line) {
          ctx.fillStyle = CUR_LINE;
          ctx.fillRect(S.gutter, y, cols * S.charW + 12, S.lineH);
        }
        ctx.fillStyle = line === cur.line ? '#aab4d0' : '#5b6379';
        ctx.textAlign = 'right';
        ctx.fillText(String(line + 1), S.gutter - 10, y + S.lineH / 2);
        ctx.textAlign = 'left';
        lineTops[line] = { row: r, ls: e.cp_line_start(d.idx, line) };

        var base = r * cols;
        var runStart = -1, runStyle = -1;
        for (var c = 0; c <= cols; c++) {
          var st = c < cols ? styles[base + c] : -1;
          if (st !== runStyle) {
            if (runStyle >= 0 && runStart >= 0) {
              ctx.fillStyle = STYLE_COLORS[runStyle & 7] || STYLE_COLORS[0];
              ctx.fillText(dec.decode(text.subarray(base + runStart, base + c)), S.gutter + runStart * S.charW, y + S.lineH / 2);
            }
            runStart = c;
            runStyle = st;
          }
        }
      }

      /* selection */
      if (d.anchor !== d.cursor) {
        for (var ln = selLo.line; ln <= selHi.line; ln++) {
          var info = lineTops[ln];
          if (!info) continue;
          var c0 = ln === selLo.line ? selLo.col : 0;
          var c1 = ln === selHi.line ? selHi.col : S.cols;
          if (c1 > c0) {
            ctx.fillStyle = SEL_BG;
            ctx.globalAlpha = 0.7;
            ctx.fillRect(S.gutter + c0 * S.charW, info.row * S.lineH + 4, (c1 - c0) * S.charW, S.lineH);
            ctx.globalAlpha = 1;
          }
        }
      }

      /* find match */
      if (fm) {
        var ml = lineColOf(d, fm.pos);
        var me = lineColOf(d, fm.pos + fm.len);
        var mInfo = lineTops[ml.line];
        if (mInfo) {
          var mx0 = ml.col;
          var mx1 = (me.line === ml.line) ? me.col : S.cols;
          ctx.fillStyle = MATCH_BG;
          ctx.fillRect(S.gutter + mx0 * S.charW, mInfo.row * S.lineH + 4, (mx1 - mx0) * S.charW, S.lineH);
        }
      }

      /* bracket pair */
      if (br) {
        [br.open, br.close].forEach(function (at) {
          var p = lineColOf(d, at);
          var bi = lineTops[p.line];
          if (!bi) return;
          ctx.fillStyle = BRACKET_BG;
          ctx.fillRect(S.gutter + p.col * S.charW, bi.row * S.lineH + 4, S.charW, S.lineH);
        });
      }

      /* caret */
      var caretRow = cur.line - d.top;
      if (caretRow < 0) { d.top = cur.line; caretRow = 0; }
      if (caretRow >= rows) { d.top = Math.max(0, cur.line - rows + 1); caretRow = cur.line - d.top; }
      ctx.fillStyle = '#e2e8f5';
      ctx.fillRect(S.gutter + cur.col * S.charW, caretRow * S.lineH + 4, 2, S.lineH);

      e.cp_free(tptr);
      e.cp_free(sptr);
      drawStatus(cur, docStats(d), docIndent(d), d);
    }

    function drawStatus(cur, stats, indent, d) {
      var lang = cstr(e, e.cp_lang_name(e.cp_lang(d.idx)));
      var ind = indent.tabs ? 'Tabs' : ('Spaces: ' + indent.width);
      status.textContent = 'Ln ' + (cur.line + 1) + ', Col ' + (cur.col + 1) + ' · ' + lang + ' · ' +
        stats.lines + ' lines · ' + stats.words + ' words · ' + stats.chars + ' chars · ' + ind +
        ' · find ' + S.find.index + ' of ' + S.find.total;
    }

    function render() {
      draw();
    }

    /* ------------------------------------------------------ editing ops */

    function ensureVisible(d, pos) {
      var lc = lineColOf(d, pos);
      if (lc.line < d.top) d.top = lc.line;
      if (lc.line >= d.top + S.rows) d.top = Math.max(0, lc.line - S.rows + 1);
    }

    function setCursor(d, pos, extend) {
      var lim = e.cp_doc_len(d.idx);
      if (pos < 0) pos = 0;
      if (pos > lim) pos = lim;
      d.cursor = pos;
      if (!extend) d.anchor = pos;
      ensureVisible(d, pos);
    }

    function typingBurst(text, len) {
      var d = curDoc();
      if (!d) return;
      if (d.anchor !== d.cursor) {
        var lo = Math.min(d.anchor, d.cursor), hi = Math.max(d.anchor, d.cursor);
        e.cp_delete(d.idx, lo, hi - lo);
        d.cursor = lo;
        d.anchor = lo;
      }
      var a = allocStr(text);
      e.cp_insert(d.idx, d.cursor, a.ptr, a.len);
      freeStr(a);
      d.cursor += len;
      d.anchor = d.cursor;
      afterEdit(d);
    }

    function afterEdit(d) {
      var lc = lineColOf(d, d.cursor);
      if (lc.line < d.top) d.top = lc.line;
      if (lc.line >= d.top + S.rows) d.top = Math.max(0, lc.line - S.rows + 1);
      if (findInput.value) refreshFind(false);
      draw();
    }

    function backspace() {
      var d = curDoc();
      if (!d) return;
      if (d.anchor !== d.cursor) {
        var lo = Math.min(d.anchor, d.cursor), hi = Math.max(d.anchor, d.cursor);
        e.cp_delete(d.idx, lo, hi - lo);
        d.cursor = lo; d.anchor = lo;
        afterEdit(d);
        return;
      }
      if (d.cursor <= 0) return;
      e.cp_delete(d.idx, d.cursor - 1, 1);
      d.cursor--; d.anchor = d.cursor;
      afterEdit(d);
    }

    function deleteForward() {
      var d = curDoc();
      if (!d) return;
      var lim = e.cp_doc_len(d.idx);
      if (d.cursor >= lim) return;
      e.cp_delete(d.idx, d.cursor, 1);
      afterEdit(d);
    }

    function newline() {
      var d = curDoc();
      if (!d) return;
      var line = e.cp_line_of(d.idx, d.cursor);
      var ls = e.cp_line_start(d.idx, line);
      var le = e.cp_line_end(d.idx, line);
      var tmp = e.cp_alloc(le - ls + 2);
      var n = e.cp_line_text(d.idx, line, tmp, le - ls + 1);
      var bytes = new Uint8Array(e.memory.buffer, tmp, n);
      var indent = '';
      for (var i = 0; i < n && (bytes[i] === 32 || bytes[i] === 9); i++) indent += String.fromCharCode(bytes[i]);
      e.cp_free(tmp);
      typingBurst('\n' + indent, 1 + indent.length);
    }

    function indentSelection() {
      var d = curDoc();
      if (!d) return;
      var ind = docIndent(d);
      var pad = ind.tabs ? '\t' : ' '.repeat(Math.max(1, ind.width));
      var out = e.cp_alloc(16);
      var lo = Math.min(d.anchor, d.cursor), hi = Math.max(d.anchor, d.cursor);
      e.cp_lineop(d.idx, 5, lo, hi, ind.width, out);
      var a = new Int32Array(e.memory.buffer, out, 2);
      d.anchor = a[0]; d.cursor = a[1] > a[0] ? a[1] : a[0];
      e.cp_free(out);
      afterEdit(d);
      return pad;
    }

    function toggleComment() {
      var d = curDoc();
      if (!d) return;
      var out = e.cp_alloc(16);
      var lo = Math.min(d.anchor, d.cursor), hi = Math.max(d.anchor, d.cursor);
      e.cp_lineop(d.idx, 4, lo, hi, 4, out);
      var a = new Int32Array(e.memory.buffer, out, 2);
      d.anchor = a[0];
      d.cursor = a[1] > a[0] ? a[1] : a[0];
      e.cp_free(out);
      afterEdit(d);
    }

    function undo() {
      var d = curDoc();
      if (!d) return;
      if (e.cp_undo(d.idx)) {
        d.cursor = Math.min(d.cursor, e.cp_doc_len(d.idx));
        d.anchor = d.cursor;
        afterEdit(d);
      }
    }

    function redo() {
      var d = curDoc();
      if (!d) return;
      if (e.cp_redo(d.idx)) {
        d.cursor = Math.min(d.cursor, e.cp_doc_len(d.idx));
        d.anchor = d.cursor;
        afterEdit(d);
      }
    }

    /* ---------------------------------------------------------- find */

    function findFlags(backward, wrap) {
      return (S.find.icase ? 1 : 0) | (S.find.regex ? 2 : 0) | (backward ? 4 : 0) | (wrap ? 8 : 0);
    }

    function refreshFind(jump) {
      var d = curDoc();
      var q = findInput.value;
      if (!d || !q) {
        S.find.total = 0; S.find.index = 0; S.find.matchPos = -1; S.find.matchLen = 0;
        countEl.textContent = '0 of 0';
        if (jump) draw();
        return;
      }
      var qp = allocStr(q);
      S.find.total = e.cp_count(d.idx, qp.ptr, findFlags(false, false));
      var from = d.cursor;
      var out = e.cp_alloc(20);
      var ok = e.cp_find(d.idx, qp.ptr, from, findFlags(false, true), out);
      var a = new Int32Array(e.memory.buffer, out, 5);
      if (ok) {
        S.find.matchPos = a[0];
        S.find.matchLen = a[1];
        S.find.index = a[2];
        if (jump) {
          d.anchor = a[0];
          d.cursor = a[0] + a[1];
          ensureVisible(d, a[0]);
        }
      } else {
        S.find.matchPos = -1; S.find.matchLen = 0; S.find.index = 0;
      }
      e.cp_free(out);
      e.cp_free(qp.ptr);
      countEl.textContent = S.find.total > 0 ? (S.find.index + ' of ' + S.find.total) : 'no matches';
      if (jump) draw();
    }

    function findStep(backward) {
      var d = curDoc();
      var q = findInput.value;
      if (!d || !q) return;
      var qp = allocStr(q);
      var out = e.cp_alloc(20);
      var from = backward ? Math.max(0, Math.min(d.anchor, d.cursor)) : Math.max(d.anchor, d.cursor) + 1;
      var flags = findFlags(backward, true);
      var ok = e.cp_find(d.idx, qp.ptr, from, flags | 8, out);
      var a = new Int32Array(e.memory.buffer, out, 5);
      if (ok && a[4]) {
        S.find.matchPos = a[0]; S.find.matchLen = a[1]; S.find.index = a[2]; S.find.total = a[3];
        d.anchor = a[0];
        d.cursor = a[0] + a[1];
        ensureVisible(d, a[0]);
        countEl.textContent = a[2] + ' of ' + a[3];
      }
      e.cp_free(out);
      e.cp_free(qp.ptr);
      draw();
    }

    function doReplace(all) {
      var d = curDoc();
      var q = findInput.value;
      if (!d || !q) return;
      var qp = allocStr(q);
      var rp = allocStr(replInput.value);
      var flags = (S.find.icase ? 1 : 0) | (S.find.regex ? 2 : 0);
      var n = e.cp_replace(d.idx, qp.ptr, rp.ptr, flags, all ? 1 : 0);
      e.cp_free(qp.ptr);
      e.cp_free(rp.ptr);
      refreshFind(false);
      countEl.textContent = n > 0 ? ('replaced ' + n) : 'no matches';
      draw();
      return n;
    }

    /* ------------------------------------------------------- keyboard */

    function focusInput() {
      try { input.focus({ preventScroll: true }); } catch (err) { input.focus(); }
    }

    function onKey(ev) {
      var d = curDoc();
      if (!d) return;
      var k = ev.key;
      var mod = ev.metaKey || ev.ctrlKey;
      if (mod && (k === 'z' || k === 'Z')) {
        ev.preventDefault();
        if (ev.shiftKey) redo(); else undo();
        return;
      }
      if (mod && (k === 'y' || k === 'Y')) { ev.preventDefault(); redo(); return; }
      if (mod && (k === 'a' || k === 'A')) {
        ev.preventDefault();
        d.anchor = 0;
        d.cursor = e.cp_doc_len(d.idx);
        draw();
        return;
      }
      if (mod && (k === 'f' || k === 'F')) {
        ev.preventDefault();
        findInput.focus();
        findInput.select();
        return;
      }
      if (mod && k === '/') { ev.preventDefault(); toggleComment(); return; }
      if (k === 'Escape') { input.blur(); return; }
      if (k === 'ArrowLeft' || k === 'ArrowRight' || k === 'ArrowUp' || k === 'ArrowDown') {
        ev.preventDefault();
        moveCaret(k, ev.shiftKey, mod);
        return;
      }
      if (k === 'Home') { ev.preventDefault(); setCursor(d, e.cp_line_start(d.idx, e.cp_line_of(d.idx, d.cursor)), ev.shiftKey); draw(); return; }
      if (k === 'End') { ev.preventDefault(); setCursor(d, e.cp_line_end(d.idx, e.cp_line_of(d.idx, d.cursor)), ev.shiftKey); draw(); return; }
      if (k === 'Backspace') { ev.preventDefault(); backspace(); return; }
      if (k === 'Delete') { ev.preventDefault(); deleteForward(); return; }
      if (k === 'Enter') { ev.preventDefault(); newline(); return; }
      if (k === 'Tab') { ev.preventDefault(); indentSelection(); return; }
      if (mod || ev.altKey) return;
      if (k.length === 1) {
        ev.preventDefault();
        typingBurst(k, enc.encode(k).length);
      }
    }

    function moveCaret(k, extend, mod) {
      var d = curDoc();
      var pos = d.cursor;
      if (k === 'ArrowLeft') {
        pos = d.cursor - 1;
      } else if (k === 'ArrowRight') {
        pos = d.cursor + 1;
      } else {
        var lc = lineColOf(d, d.cursor);
        var goal = mod ? lc.col : lc.col;
        var target = lc.line + (k === 'ArrowUp' ? -1 : 1);
        var n = e.cp_line_count(d.idx);
        if (target < 0) target = 0;
        if (target >= n) target = n - 1;
        pos = byteAtCol(d, target, goal);
      }
      setCursor(d, pos, extend);
      draw();
    }

    function onInput() {
      /* IME / paste fallback: the textarea holds nothing we track */
      var v = input.value;
      if (v) {
        input.value = '';
        typingBurst(v, enc.encode(v).length);
      }
    }

    function onPaste(ev) {
      var t = (ev.clipboardData || window.clipboardData).getData('text');
      if (t) { ev.preventDefault(); typingBurst(t, enc.encode(t).length); }
    }

    /* ---------------------------------------------------------- mouse */

    function canvasPos(ev) {
      var r = canvas.getBoundingClientRect();
      return { x: ev.clientX - r.left, y: ev.clientY - r.top };
    }

    function hitTest(ev) {
      var d = curDoc();
      var p = canvasPos(ev);
      var row = Math.floor((p.y - 4) / S.lineH);
      if (row < 0) row = 0;
      if (row >= S.rows) row = S.rows - 1;
      var col = Math.floor((p.x - S.gutter) / S.charW);
      if (col < 0) col = 0;
      var line = d.top + row;
      var n = e.cp_line_count(d.idx);
      if (line >= n) line = n - 1;
      var byte = byteAtCol(d, line, col);
      return byte;
    }

    var dragging = false;
    function onDown(ev) {
      if (!curDoc()) return;
      dragging = true;
      focusInput();
      setCursor(curDoc(), hitTest(ev), ev.shiftKey);
      draw();
      if (ev.preventDefault) ev.preventDefault();
    }
    function onMove(ev) {
      if (!dragging) return;
      var d = curDoc();
      if (!d) return;
      setCursor(d, hitTest(ev), true);
      draw();
    }
    function onUp() { dragging = false; }

    function onWheel(ev) {
      var d = curDoc();
      if (!d) return;
      ev.preventDefault();
      d.top = Math.max(0, d.top + (ev.deltaY > 0 ? 2 : -2));
      var maxTop = Math.max(0, e.cp_line_count(d.idx) - 1);
      if (d.top > maxTop) d.top = maxTop;
      draw();
    }

    /* ------------------------------------------------------ wiring */

    input.addEventListener('keydown', onKey);
    input.addEventListener('input', onInput);
    input.addEventListener('paste', onPaste);
    canvas.addEventListener('mousedown', onDown);
    window.addEventListener('mousemove', onMove);
    window.addEventListener('mouseup', onUp);
    canvas.addEventListener('wheel', onWheel, { passive: false });
    canvas.addEventListener('click', function () { focusInput(); });

    findInput.addEventListener('input', function () { refreshFind(true); });
    findInput.addEventListener('keydown', function (ev) {
      if (ev.key === 'Enter') { ev.preventDefault(); findStep(ev.shiftKey); }
      if (ev.key === 'Escape') { ev.preventDefault(); focusInput(); }
    });
    replInput.addEventListener('keydown', function (ev) {
      if (ev.key === 'Enter') { ev.preventDefault(); doReplace(ev.shiftKey); }
    });
    nextBtn.addEventListener('click', function () { findStep(false); focusInput(); });
    prevBtn.addEventListener('click', function () { findStep(true); focusInput(); });
    reBtn.addEventListener('click', function () {
      S.find.regex = !S.find.regex;
      reBtn.classList.toggle('active', S.find.regex);
      refreshFind(true);
    });
    caseBtn.addEventListener('click', function () {
      S.find.icase = !S.find.icase;
      caseBtn.classList.toggle('active', S.find.icase);
      refreshFind(true);
    });
    replBtn.addEventListener('click', function () { doReplace(false); });
    replAllBtn.addEventListener('click', function () { doReplace(true); });
    commentBtn.addEventListener('click', function () { toggleComment(); focusInput(); });
    undoBtn.addEventListener('click', function () { undo(); focusInput(); });

    function onResize() { layout(); draw(); }
    window.addEventListener('resize', onResize);

    /* ------------------------------------------------------ start */

    layout();
    SAMPLES.forEach(function (s, i) { openSample(s, i === 0); });
    selectTab(0);
    syncTabs();
    refreshFind(false);
    draw();
    focusInput();

    handle = {
      wasm: e,
      state: S,
      redraw: draw,
      text: function (i) { return docText(S.docs[i === undefined ? S.cur : i]); },
      cursor: function () { var d = curDoc(); return { cursor: d.cursor, anchor: d.anchor, top: d.top }; },
      find: function (q, flags, from) {
        var d = curDoc();
        var qp = allocStr(q);
        var out = e.cp_alloc(20);
        var ok = e.cp_find(d.idx, qp.ptr, from || 0, flags || 0, out);
        var a = new Int32Array(e.memory.buffer, out, 5);
        var r = { ok: !!ok, pos: a[0], len: a[1], index: a[2], total: a[3] };
        e.cp_free(out);
        e.cp_free(qp.ptr);
        return r;
      },
      findBar: function (q) {
        findInput.value = q;
        refreshFind(true);
        return countEl.textContent;
      },
      pixelHash: function () {
        var img = ctx.getImageData(0, 0, canvas.width, canvas.height).data;
        var h = 2166136261;
        for (var i = 0; i < img.length; i += 17) { h ^= img[i]; h = (h * 16777619) >>> 0; }
        return h >>> 0;
      },
      cleanup: function () {
        window.removeEventListener('resize', onResize);
        window.removeEventListener('mousemove', onMove);
        window.removeEventListener('mouseup', onUp);
      }
    };
    return handle;
  }

  function stop() {
    if (handle && handle.cleanup) handle.cleanup();
    handle = null;
  }

  window.CPCody = {
    mount: mount,
    stop: stop,
    current: function () { return handle; }
  };
})();
