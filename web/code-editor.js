/*
 * code-editor.js — browser harness for the C+ code editor WebAssembly module.
 *
 * The shared editor core (apps/code-editor/src/editor_core.hp: TextBuffer,
 * UndoHistory, TextSearch, LanguageMap, SyntaxHighlighter) is compiled to
 * web/wasm/code-editor.wasm by web/build-wasm.sh. This file owns the browser
 * chrome (tabs, find/replace bar, go-to-line, status bar, canvas caret and
 * selection) and drives the exported cp_* entry points: the core renders the
 * visible rows (text + one highlight style per cell), and every edit, undo
 * and search goes back into it.
 */
(function () {
  'use strict';

  var PALETTES = {
    dark: {
      bg: '#1e2028', gutterBg: '#191b22', gutterText: '#6e788c', text: '#d6dcf0',
      curLine: '#262a34', sel: '#3a5278', match: '#5a4a1a', caret: '#e8edf9',
      styles: ['#d6dcf0', '#c678dd', '#e5c07b', '#98c379', '#6e788c', '#d19a66', '#61afef', '#7cc4ff', '#e06c75', '#f0cd82']
    },
    light: {
      bg: '#fafafa', gutterBg: '#f0f0f0', gutterText: '#8a8f98', text: '#24292f',
      curLine: '#eef2fb', sel: '#cce0ff', match: '#ffe08a', caret: '#24292f',
      styles: ['#24292f', '#a626a4', '#c18401', '#50a14f', '#a0a1a7', '#986801', '#4078f2', '#0184bc', '#e45649', '#986801']
    }
  };

  var TAB_WIDTH = 4;
  var CHAR_W = 8;
  var LINE_H = 18;
  var GUTTER = 48;
  var FONT = '13px ui-monospace, SFMono-Regular, Menlo, Consolas, "Liberation Mono", monospace';

  var WRAP_FLAG = 2;
  var CASE_FLAG = 1;

  var SAMPLES = [
    {
      name: 'welcome.cp',
      text: '/* welcome.cp — a small Modern C+ program opened by the C+ code editor demo.\n *\n * C+ adds classes with methods, references, deterministic drops and a\n * standard library on top of C. This file highlights keywords, types,\n * strings, numbers, preprocessor lines and comments in the editor.\n */\n#include <stdio.h>\n#include <string.h>\n#include "cplus/cplus.h"\n\n#define MAX_TASKS 16\n\nclass Task {\n    char title[64];\n    int priority;\n    int done;\n\n    Task(const char *name, int prio) {\n        self->priority = prio;\n        self->done = 0;\n        snprintf(self->title, sizeof self->title, "%s", name);\n    }\n\n    void complete(void) {\n        self->done = 1;\n    }\n\n    int score(void) {\n        if (self->done)\n            return 0;\n        return self->priority * 10;\n    }\n};\n\nclass TaskBoard {\n    Task *items[MAX_TASKS];\n    int count;\n\n    TaskBoard(void) { self->count = 0; }\n\n    int add(Task *task) {\n        if (self->count >= MAX_TASKS)\n            return -1;\n        self->items[self->count] = task;\n        self->count++;\n        return self->count;\n    }\n\n    int total_score(void) {\n        int sum = 0;\n        for (int i = 0; i < self->count; i++)\n            sum += self->items[i]->score();\n        return sum;\n    }\n};\n\nint main(void) {\n    TaskBoard board = TaskBoard();\n    Task first = Task("write the editor", 3);\n    Task second = Task("test the editor", 5);\n\n    board.add(&first);\n    board.add(&second);\n    first.complete();\n\n    printf("open tasks score: %d\\n", board.total_score());\n    printf("the board holds %d tasks\\n", 2);\n    return 0;\n}\n'
    },
    {
      name: 'util.py',
      text: '"""Small helpers used by the browser demo."""\n\n\nclass Buffer:\n    def __init__(self, text=""):\n        self.lines = text.splitlines()\n\n    def find(self, needle):\n        hits = []\n        for i, line in enumerate(self.lines):\n            if needle in line:\n                hits.append((i + 1, line.index(needle)))\n        return hits\n\n\ndef word_count(text):\n    # count the words in a text\n    return len(text.split())\n\n\nif __name__ == "__main__":\n    buf = Buffer("alpha beta\\nbeta gamma\\n")\n    print(buf.find("beta"))\n'
    },
    {
      name: 'app.js',
      text: '// tiny event bus used by the demo page\nconst listeners = new Map();\n\nexport function on(name, fn) {\n  const list = listeners.get(name) || [];\n  list.push(fn);\n  listeners.set(name, list);\n  return () => off(name, fn);\n}\n\nexport function emit(name, payload) {\n  for (const fn of listeners.get(name) || []) fn(payload);\n}\n\nconst banner = `code editor ${1 + 1}`;\nconsole.log(banner);\n'
    },
    {
      name: 'data.json',
      text: '{\n  "name": "code-editor",\n  "language": "C+",\n  "tabs": ["welcome.cp", "util.py", "app.js"],\n  "features": ["tabs", "find", "replace", "go to line"],\n  "version": 1\n}\n'
    },
    {
      name: 'notes.md',
      text: '# C+ code editor\n\nA GTK4 + GtkSourceView editor written in Modern C+ whose core also runs as\nWebAssembly in this page.\n\n## Try it\n\n- type in the editor\n- `Ctrl+F` or the Find box: search, `Aa` for match case\n- `Ctrl+G` or Go To: jump to a line\n- the Theme button switches between light and dark\n\n```c\nint main(void) { return 0; }\n```\n'
    },
    {
      name: 'deploy.sh',
      text: '#!/bin/sh\n# build and publish the showcase\nset -eu\n\nfor app in "$@"; do\n  echo "building $app"\ndone\n\nif [ -d dist ]; then\n  echo "publishing the bundle"\nfi\n'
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

  function injectStyles() {
    if (document.getElementById('ce-style')) return;
    var st = document.createElement('style');
    st.id = 'ce-style';
    st.textContent =
      '.ce { display: flex; flex-direction: column; gap: 8px; }\n' +
      '.ce-tabs { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; }\n' +
      '.ce-tab { cursor: pointer; font: 12px/1.2 var(--mono, monospace); color: #cfe0ff; background: rgba(99,215,255,0.07); border: 1px solid rgba(99,215,255,0.22); border-radius: 8px 8px 0 0; padding: 6px 10px; }\n' +
      '.ce-tab.active { background: linear-gradient(180deg, rgba(99,215,255,0.28), rgba(167,139,250,0.18)); border-color: rgba(99,215,255,0.9); color: #ffffff; }\n' +
      '.ce-tab .ce-x { margin-left: 6px; opacity: 0.7; }\n' +
      '.ce-bar { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; }\n' +
      '.ce-btn { cursor: pointer; font: 12px/1.2 var(--mono, monospace); color: #cfe0ff; background: rgba(99,215,255,0.07); border: 1px solid rgba(99,215,255,0.22); border-radius: 8px; padding: 5px 8px; }\n' +
      '.ce-btn:hover { background: rgba(99,215,255,0.16); border-color: rgba(99,215,255,0.55); }\n' +
      '.ce-btn.active { background: linear-gradient(180deg, rgba(99,215,255,0.28), rgba(167,139,250,0.18)); border-color: rgba(99,215,255,0.9); color: #ffffff; }\n' +
      '.ce-find, .ce-gotoin, .ce-repl { font: 12px/1.2 var(--mono, monospace); color: #e8edf9; background: #0b1020; border: 1px solid var(--line, #263041); border-radius: 8px; padding: 5px 8px; width: 150px; }\n' +
      '.ce-findbar, .ce-gotobar { display: none; flex-wrap: wrap; gap: 6px; align-items: center; }\n' +
      '.ce-findbar.show, .ce-gotobar.show { display: flex; }\n' +
      '.ce-count { font: 11.5px/1.2 var(--mono, monospace); color: var(--dim, #8b95a7); min-width: 68px; }\n' +
      '.ce-stage { border-radius: 12px; overflow: hidden; border: 1px solid var(--line, #263041); background: #191b22; box-shadow: 0 24px 60px -30px rgba(0,0,0,0.9); }\n' +
      '.ce-canvas { display: block; outline: none; cursor: text; }\n' +
      '.ce-status { font: 11.5px/1.4 var(--mono, monospace); color: var(--dim, #8b95a7); min-height: 16px; }\n' +
      '.ce-input { position: absolute; left: -9999px; top: 0; width: 1px; height: 1px; opacity: 0; }\n';
    document.head.appendChild(st);
  }

  async function mount(body, opts) {
    stop();
    opts = opts || {};
    var b64 = (window.CP_WASM_B64 || {})['code-editor'];
    if (!b64) throw new Error('missing wasm bundle entry for code-editor');
    var mod = await WebAssembly.instantiate(decodeB64(b64), {
      env: { now_ms: function () { return performance.now(); } }
    });
    var e = mod.instance.exports;
    e.cp_init();
    injectStyles();

    var enc = new TextEncoder();
    var dec = new TextDecoder();

    var mem = function () { return new Uint8Array(e.memory.buffer); };
    function putStr(s) {
      var b = enc.encode(s);
      var p = e.cp_alloc(b.length + 1);
      var m = mem();
      m.set(b, p);
      m[p + b.length] = 0;
      return { ptr: p, len: b.length };
    }
    function freeStr(r) { if (r && r.ptr) e.cp_free(r.ptr); }
    function cstr(p) {
      if (!p) return '';
      var m = mem();
      var end = p;
      while (m[end]) end++;
      return dec.decode(m.subarray(p, end));
    }
    function callWithStr(s, fn) {
      var r = putStr(s);
      try { return fn(r.ptr, r.len); } finally { freeStr(r); }
    }

    var S = {
      e: e,
      docs: [],
      cur: 0,
      firstLine: 0,
      caret: 0,
      anchor: 0,
      theme: 'dark',
      cols: 80,
      rows: 24,
      dpr: 1,
      find: { total: 0, index: 0, offset: -1, len: 0, caseSensitive: false },
      outT: 0, outS: 0, outRows: 0, outCols: 0
    };

    /* ------------------------------------------------------------ DOM */

    var root = el('div', 'ce');
    var tabbar = el('div', 'ce-tabs');
    var bar = el('div', 'ce-bar');
    var findBar = el('div', 'ce-findbar');
    var gotoBar = el('div', 'ce-gotobar');

    var newBtn = el('button', 'ce-btn', 'New');
    var openBtn = el('button', 'ce-btn', 'Open');
    var saveBtn = el('button', 'ce-btn', 'Save');
    var findBtn = el('button', 'ce-btn', 'Find');
    var gotoBtn = el('button', 'ce-btn', 'Go To');
    var themeBtn = el('button', 'ce-btn', 'Theme');
    [newBtn, openBtn, saveBtn, findBtn, gotoBtn, themeBtn].forEach(function (b) { b.type = 'button'; bar.appendChild(b); });
    var langEl = el('span', 'ce-count');
    bar.appendChild(langEl);

    var fileInput = el('input', 'ce-input');
    fileInput.type = 'file';
    fileInput.accept = '.cp,.hp,.c,.h,.py,.js,.json,.md,.sh,.txt,text/*';
    fileInput.style.display = 'none';
    bar.appendChild(fileInput);

    var findInput = el('input', 'ce-find');
    findInput.type = 'search';
    findInput.placeholder = 'Find in file…';
    findInput.setAttribute('aria-label', 'Find');
    var replInput = el('input', 'ce-repl');
    replInput.type = 'text';
    replInput.placeholder = 'Replace with…';
    var caseBtn = el('button', 'ce-btn ce-case', 'Aa');
    caseBtn.type = 'button';
    caseBtn.title = 'Match case';
    var prevBtn = el('button', 'ce-btn ce-prev', 'Prev');
    var nextBtn = el('button', 'ce-btn ce-next', 'Next');
    var replOneBtn = el('button', 'ce-btn ce-replone', 'Replace');
    var replAllBtn = el('button', 'ce-btn ce-replall', 'Replace All');
    prevBtn.type = nextBtn.type = replOneBtn.type = replAllBtn.type = 'button';
    var countEl = el('span', 'ce-count');
    var closeFindBtn = el('button', 'ce-btn ce-closefind', '×');
    closeFindBtn.type = 'button';
    [findInput, caseBtn, prevBtn, nextBtn, replInput, replOneBtn, replAllBtn, countEl, closeFindBtn].forEach(function (n) { findBar.appendChild(n); });

    var gotoInput = el('input', 'ce-gotoin');
    gotoInput.type = 'text';
    gotoInput.placeholder = 'line number';
    gotoInput.setAttribute('aria-label', 'Go to line');
    gotoBar.appendChild(el('span', 'ce-count', 'Go to line:'));
    gotoBar.appendChild(gotoInput);

    var stage = el('div', 'ce-stage');
    var canvas = el('canvas', 'ce-canvas');
    canvas.tabIndex = 0;
    stage.appendChild(canvas);
    var input = el('input', 'ce-input');
    input.type = 'text';
    input.setAttribute('autocapitalize', 'off');
    input.setAttribute('autocomplete', 'off');
    input.setAttribute('spellcheck', 'false');

    var statusEl = el('div', 'ce-status');

    root.appendChild(tabbar);
    root.appendChild(bar);
    root.appendChild(findBar);
    root.appendChild(gotoBar);
    root.appendChild(stage);
    root.appendChild(statusEl);
    root.appendChild(input);
    body.appendChild(root);

    var ctx = canvas.getContext('2d');

    /* --------------------------------------------------------- documents */

    function wasmNewDoc(name, text) {
      var np = putStr(name);
      var tp = putStr(text);
      var idx = e.cp_new_doc(np.ptr, tp.ptr, tp.len);
      freeStr(np);
      freeStr(tp);
      if (idx >= 0) S.docs.push({ name: name, idx: idx });
      return idx;
    }

    for (var si = 0; si < SAMPLES.length; si++) wasmNewDoc(SAMPLES[si].name, SAMPLES[si].text);
    e.cp_select(0);
    S.cur = 0;

    function docText() { return cstr(e.cp_doc_text(S.cur)); }
    function docLen() { return e.cp_doc_len(S.cur); }
    function lineCount() { return e.cp_line_count(S.cur); }
    function lineOf(off) { return e.cp_line_of(S.cur, off); }
    function colOf(off) { return e.cp_col_of(S.cur, off); }
    function offsetAt(line, col) { return e.cp_offset_at(S.cur, line, col); }

    function selection() {
      var a = S.anchor, c = S.caret;
      return a <= c ? { start: a, end: c } : { start: c, end: a };
    }

    function ensureVisible() {
      var l = lineOf(S.caret);
      if (l < S.firstLine) S.firstLine = l;
      if (l >= S.firstLine + S.rows) S.firstLine = l - S.rows + 1;
      var maxFirst = Math.max(0, lineCount() - 1);
      if (S.firstLine > maxFirst) S.firstLine = maxFirst;
      if (S.firstLine < 0) S.firstLine = 0;
    }

    /* ------------------------------------------------------------ layout */

    function measure() {
      var w = stage.clientWidth || 960;
      if (w > 1040) w = 1040;
      var h = 560;
      S.dpr = Math.min(2, window.devicePixelRatio || 1);
      canvas.width = Math.round(w * S.dpr);
      canvas.height = Math.round(h * S.dpr);
      canvas.style.width = w + 'px';
      canvas.style.height = h + 'px';
      ctx.setTransform(S.dpr, 0, 0, S.dpr, 0, 0);
      S.W = w;
      S.H = h;
      S.gutter = GUTTER;
      S.cols = Math.max(20, Math.floor((w - GUTTER - 14) / CHAR_W));
      S.rows = Math.max(4, Math.floor((h - 6) / LINE_H));
      if (S.outT) { e.cp_free(S.outT); e.cp_free(S.outS); }
      S.outT = e.cp_alloc(S.rows * (S.cols + 1));
      S.outS = e.cp_alloc(S.rows * S.cols);
      S.outRows = S.rows;
      S.outCols = S.cols;
    }

    /* ---------------------------------------------------------- rendering */

    function charBytes(ch) {
      var c = ch.charCodeAt(0);
      if (c < 0x80) return 1;
      if (c < 0x800) return 2;
      if (c >= 0xD800 && c <= 0xDBFF) return 4;
      return 3;
    }

    function draw() {
      var pal = PALETTES[S.theme];
      var e2 = e;
      var w = S.W, h = S.H, cols = S.cols, rows = S.rows, stride = cols + 1;
      if (S.outRows !== rows || S.outCols !== cols) measure();
      ctx.fillStyle = pal.bg;
      ctx.fillRect(0, 0, w, h);
      ctx.fillStyle = pal.gutterBg;
      ctx.fillRect(0, 0, S.gutter, h);

      var n = e2.cp_render(S.cur, S.firstLine, rows, cols, S.outT, S.outS);
      var m = mem();
      var caretLine = lineOf(S.caret);
      var caretCol = colOf(S.caret);
      var sel = selection();
      var f = S.find;
      var total = e2.cp_line_count(S.cur);

      ctx.font = FONT;
      ctx.textBaseline = 'alphabetic';

      for (var r = 0; r < rows; r++) {
        var line = S.firstLine + r;
        if (line >= total) break;
        var y = r * LINE_H;
        if (line === caretLine) {
          ctx.fillStyle = pal.curLine;
          ctx.fillRect(S.gutter, y, w - S.gutter, LINE_H);
        }
        var lineStart = offsetAt(line, 0);
        var lineEnd = offsetAt(line, 100000);
        // selection band
        if (sel.end > sel.start && sel.start < lineEnd + 1 && sel.end > lineStart) {
          var from = Math.max(sel.start, lineStart) - lineStart;
          var to = Math.min(sel.end, lineEnd) - lineStart;
          if (to > from || (line === lineOf(sel.end) && sel.end === lineStart)) {
            ctx.fillStyle = pal.sel;
            ctx.fillRect(S.gutter + from * CHAR_W, y, Math.max(2, (to - from) * CHAR_W), LINE_H);
          }
        }
        // find match band
        if (f.offset >= 0 && f.len > 0 && f.offset < lineEnd + 1 && f.offset + f.len > lineStart) {
          var ffrom = Math.max(f.offset, lineStart) - lineStart;
          var fto = Math.min(f.offset + f.len, lineEnd) - lineStart;
          if (fto > ffrom) {
            ctx.fillStyle = pal.match;
            ctx.fillRect(S.gutter + ffrom * CHAR_W, y, (fto - ffrom) * CHAR_W, LINE_H);
          }
        }
        // line number
        ctx.fillStyle = line === caretLine ? pal.text : pal.gutterText;
        ctx.textAlign = 'right';
        ctx.fillText(String(line + 1), S.gutter - 8, y + 13);
        ctx.textAlign = 'left';
        if (r >= n) continue;
        var rowText = dec.decode(m.subarray(S.outT + r * stride, S.outT + r * stride + cols));
        var styleBase = S.outS + r * cols;
        var x = S.gutter;
        var byteAt = 0;
        var i = 0;
        while (i < rowText.length && rowText[i] !== '\u0000') {
          var style = m[styleBase + byteAt] || 0;
          var run = '';
          var startX = x;
          while (i < rowText.length && rowText[i] !== '\u0000') {
            var st = m[styleBase + byteAt] || 0;
            if (st !== style) break;
            run += rowText[i];
            byteAt += charBytes(rowText[i]);
            x += CHAR_W;
            i++;
          }
          if (run.length) {
            ctx.fillStyle = pal.styles[style] || pal.text;
            ctx.fillText(run, startX, y + 13);
          }
        }
      }
      if (caretLine >= S.firstLine && caretLine < S.firstLine + rows) {
        var cx = S.gutter + caretCol * CHAR_W;
        var cy = (caretLine - S.firstLine) * LINE_H;
        ctx.fillStyle = pal.caret;
        ctx.fillRect(cx, cy + 1, 1.5, LINE_H - 2);
      }
      stage.style.background = pal.bg;
    }

    /* ------------------------------------------------------------ status */

    function rebuildTabs() {
      tabbar.textContent = '';
      S.docs.forEach(function (d, i) {
        var t = el('button', 'ce-tab' + (i === S.cur ? ' active' : ''));
        t.type = 'button';
        t.appendChild(el('span', '', d.name));
        var x = el('span', 'ce-x', '×');
        t.appendChild(x);
        t.addEventListener('click', function (ev) {
          if (ev.target === x) { closeDoc(i); return; }
          switchDoc(i);
        });
        tabbar.appendChild(t);
      });
      var add = el('button', 'ce-btn ce-addtab', '+ New');
      add.type = 'button';
      add.addEventListener('click', function () {
        wasmNewDoc('untitled-' + (S.docs.length + 1) + '.txt', '');
        switchDoc(S.docs.length - 1);
      });
      tabbar.appendChild(add);
    }

    function updateChrome() {
      var line = lineOf(S.caret) + 1;
      var col = colOf(S.caret) + 1;
      var lang = cstr(e.cp_doc_lang_name(S.cur));
      var sel = selection();
      var selLen = sel.end - sel.start;
      statusEl.textContent = 'Ln ' + line + ', Col ' + col +
        '  ·  ' + lineCount() + ' lines  ·  ' + docLen() + ' bytes  ·  ' + lang +
        '  ·  ' + S.theme + (selLen > 0 ? '  ·  ' + selLen + ' selected' : '');
      langEl.textContent = 'language ' + lang + ' · theme ' + S.theme;
      statusEl.className = 'ce-status';
    }

    function redraw() {
      ensureVisible();
      draw();
      updateChrome();
    }

    function switchDoc(i) {
      if (i < 0 || i >= S.docs.length) return;
      S.cur = i;
      e.cp_select(i);
      S.caret = 0;
      S.anchor = 0;
      S.firstLine = 0;
      S.find = { total: 0, index: 0, offset: -1, len: 0, caseSensitive: S.find.caseSensitive };
      countEl.textContent = '';
      rebuildTabs();
      redraw();
    }

    function closeDoc(i) {
      if (S.docs.length <= 1) return;
      e.cp_close_doc(i);
      S.docs.splice(i, 1);
      for (var k = 0; k < S.docs.length; k++) S.docs[k].idx = k;
      S.cur = Math.min(S.cur, S.docs.length - 1);
      e.cp_select(S.cur);
      S.caret = 0;
      S.anchor = 0;
      S.firstLine = 0;
      rebuildTabs();
      redraw();
    }

    function setCaret(off, extend) {
      S.caret = Math.max(0, Math.min(off, docLen()));
      if (!extend) S.anchor = S.caret;
      redraw();
    }

    /* ------------------------------------------------------------ editing */

    function insertText(text) {
      if (!text) return;
      var sel = selection();
      var at = sel.start;
      if (sel.end > sel.start) {
        e.cp_erase(S.cur, sel.start, sel.end - sel.start);
        at = sel.start;
      }
      var next = callWithStr(text, function (ptr, len) {
        return e.cp_insert(S.cur, at, ptr, len);
      });
      S.caret = next;
      S.anchor = next;
      S.find.offset = -1;
      redraw();
    }

    function eraseBack() {
      var sel = selection();
      if (sel.end > sel.start) {
        e.cp_erase(S.cur, sel.start, sel.end - sel.start);
        S.caret = sel.start;
        S.anchor = sel.start;
      } else if (S.caret > 0) {
        e.cp_erase(S.cur, S.caret - 1, 1);
        S.caret -= 1;
        S.anchor = S.caret;
      }
      S.find.offset = -1;
      redraw();
    }

    function eraseForward() {
      var sel = selection();
      if (sel.end > sel.start) {
        e.cp_erase(S.cur, sel.start, sel.end - sel.start);
        S.caret = sel.start;
        S.anchor = sel.start;
      } else if (S.caret < docLen()) {
        e.cp_erase(S.cur, S.caret, 1);
      }
      S.find.offset = -1;
      redraw();
    }

    function moveCaret(off, extend) {
      S.caret = Math.max(0, Math.min(off, docLen()));
      if (!extend) S.anchor = S.caret;
      redraw();
    }

    function lineHome(extend) {
      var l = lineOf(S.caret);
      var start = offsetAt(l, 0);
      var col = S.caret - start;
      var text = docText();
      var first = start;
      while (first < start + col && (text[first] === ' ' || text[first] === '\t')) first++;
      // smart home: toggle between first non-blank and column 0
      moveCaret(S.caret === first ? start : first, extend);
    }

    function undo() {
      var at = e.cp_undo(S.cur);
      if (at >= 0) { S.caret = at; S.anchor = at; S.find.offset = -1; redraw(); }
    }

    function redo() {
      var at = e.cp_redo(S.cur);
      if (at >= 0) { S.caret = at; S.anchor = at; S.find.offset = -1; redraw(); }
    }

    /* -------------------------------------------------------------- find */

    function findFlags() {
      return WRAP_FLAG | (S.find.caseSensitive ? CASE_FLAG : 0);
    }

    function showFind(which) {
      findBar.classList.add('show');
      gotoBar.classList.remove('show');
      if (which === 'replace') replInput.focus();
      else { findInput.focus(); findInput.select(); }
    }

    function applyMatch(hit, qlen) {
      if (hit < 0) {
        S.find.offset = -1;
        countEl.textContent = 'no matches';
        draw();
        updateChrome();
        return;
      }
      var q = findInput.value;
      var total = callWithStr(q, function (ptr) { return e.cp_count(S.cur, ptr, findFlags()); });
      var index = callWithStr(q, function (ptr) { return e.cp_index_of(S.cur, ptr, hit, findFlags()); });
      S.find.total = total;
      S.find.index = index;
      S.find.offset = hit;
      S.find.len = qlen;
      S.anchor = hit;
      S.caret = hit + qlen;
      countEl.textContent = index + ' of ' + total;
      redraw();
    }

    function findFrom(offset, backward) {
      var q = findInput.value;
      if (!q) { countEl.textContent = ''; S.find.offset = -1; draw(); return; }
      var hit = callWithStr(q, function (ptr) {
        return backward ? e.cp_find_back(S.cur, ptr, offset, findFlags())
                        : e.cp_find(S.cur, ptr, offset, findFlags());
      });
      applyMatch(hit, enc.encode(q).length);
    }

    function findRefresh() {
      S.find.offset = -1;
      if (!findInput.value) { countEl.textContent = ''; draw(); return; }
      findFrom(S.caret, false);
    }

    function replaceOne() {
      var q = findInput.value;
      var r = replInput.value;
      if (!q) return;
      var sel = selection();
      var current = -1;
      if (sel.end > sel.start && sel.end - sel.start === enc.encode(q).length && docText().slice(sel.start, sel.end) === q)
        current = sel.start;
      if (current < 0) {
        current = callWithStr(q, function (ptr) { return e.cp_find(S.cur, ptr, S.caret, findFlags()); });
      }
      if (current < 0) { countEl.textContent = 'no matches'; return; }
      var next = callWithStr(r, function (ptr, len) {
        return e.cp_replace(S.cur, current, enc.encode(q).length, ptr, len);
      });
      S.caret = next;
      S.anchor = next;
      countEl.textContent = 'replaced 1';
      findFrom(next, false);
    }

    function replaceAll() {
      var q = findInput.value;
      var r = replInput.value;
      if (!q) return;
      var n = 0;
      var rp = putStr(r);
      var qp = putStr(q);
      n = e.cp_replace_all(S.cur, qp.ptr, rp.ptr, findFlags() & ~WRAP_FLAG);
      freeStr(rp);
      freeStr(qp);
      countEl.textContent = 'replaced ' + n;
      S.find.offset = -1;
      S.anchor = 0;
      S.caret = 0;
      redraw();
    }

    function gotoLine() {
      var n = parseInt(gotoInput.value, 10);
      if (!(n > 0)) return;
      n = Math.min(n, lineCount());
      var off = offsetAt(n - 1, 0);
      S.caret = off;
      S.anchor = off;
      gotoBar.classList.remove('show');
      redraw();
      input.focus();
    }

    /* ----------------------------------------------------------- files */

    function saveCurrent() {
      var text = docText();
      var name = S.docs[S.cur].name;
      var blob = new Blob([text], { type: 'text/plain;charset=utf-8' });
      var a = document.createElement('a');
      a.href = URL.createObjectURL(blob);
      a.download = name;
      document.body.appendChild(a);
      a.click();
      setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 200);
      countEl.textContent = 'saved ' + name;
    }

    fileInput.addEventListener('change', function () {
      var f = fileInput.files && fileInput.files[0];
      if (!f) return;
      var reader = new FileReader();
      reader.onload = function () {
        wasmNewDoc(f.name, String(reader.result || ''));
        switchDoc(S.docs.length - 1);
      };
      reader.readAsText(f);
      fileInput.value = '';
    });

    /* ----------------------------------------------------------- input */

    function onKeyDown(ev) {
      var mod = ev.metaKey || ev.ctrlKey;
      var shift = ev.shiftKey;
      var key = ev.key;
      if (mod && (key === 'z' || key === 'Z')) {
        ev.preventDefault();
        if (shift) redo(); else undo();
        return;
      }
      if (mod && (key === 'y' || key === 'Y')) { ev.preventDefault(); redo(); return; }
      if (mod && (key === 'f' || key === 'F')) { ev.preventDefault(); showFind('find'); return; }
      if (mod && (key === 'h' || key === 'H')) { ev.preventDefault(); showFind('replace'); return; }
      if (mod && (key === 'g' || key === 'G')) {
        ev.preventDefault();
        if (shift) { findFrom(S.anchor > 0 ? S.anchor - 1 : docLen(), true); input.focus(); }
        else { gotoBar.classList.add('show'); gotoInput.focus(); gotoInput.select(); }
        return;
      }
      if (mod && (key === 's' || key === 'S')) { ev.preventDefault(); saveCurrent(); return; }
      if (mod && (key === 'a' || key === 'A')) {
        ev.preventDefault();
        S.anchor = 0;
        S.caret = docLen();
        redraw();
        return;
      }
      if (key === 'Escape') {
        findBar.classList.remove('show');
        gotoBar.classList.remove('show');
        input.focus();
        return;
      }
      if (key === 'Enter' || key === '\n' || key === '\r') {
        ev.preventDefault();
        var text = docText();
        var lineStart = offsetAt(lineOf(S.caret), 0);
        var indent = '';
        for (var i = lineStart; i < S.caret; i++) {
          if (text[i] === ' ' || text[i] === '\t') indent += text[i];
          else break;
        }
        insertText('\n' + indent);
        return;
      }
      if (key === 'Tab') {
        ev.preventDefault();
        var sel = selection();
        if (sel.end > sel.start) {
          // indent every line of the selection
          var fromLine = lineOf(sel.start);
          var toLine = lineOf(sel.end);
          for (var l = toLine; l >= fromLine; l--) {
            var at = offsetAt(l, 0);
            callWithStr('    ', function (ptr, len) { e.cp_insert(S.cur, at, ptr, len); return 0; });
          }
          S.caret = sel.end + 4 * (toLine - fromLine + 1);
          S.anchor = sel.start + 4;
          redraw();
        } else {
          insertText('    ');
        }
        return;
      }
      if (key === 'Backspace') { ev.preventDefault(); eraseBack(); return; }
      if (key === 'Delete') { ev.preventDefault(); eraseForward(); return; }
      if (key === 'ArrowLeft') {
        ev.preventDefault();
        if (!shift && selection().end > selection().start) moveCaret(selection().start, false);
        else moveCaret(S.caret - 1, shift);
        return;
      }
      if (key === 'ArrowRight') {
        ev.preventDefault();
        if (!shift && selection().end > selection().start) moveCaret(selection().end, false);
        else moveCaret(S.caret + 1, shift);
        return;
      }
      if (key === 'ArrowUp') { ev.preventDefault(); moveLines(-1, shift); return; }
      if (key === 'ArrowDown') { ev.preventDefault(); moveLines(1, shift); return; }
      if (key === 'Home') { ev.preventDefault(); lineHome(shift); return; }
      if (key === 'End') {
        ev.preventDefault();
        moveCaret(offsetAt(lineOf(S.caret), 100000), shift);
        return;
      }
      if (key === 'PageUp') { ev.preventDefault(); moveLines(-S.rows, shift); return; }
      if (key === 'PageDown') { ev.preventDefault(); moveLines(S.rows, shift); return; }
    }

    function moveLines(delta, extend) {
      var line = lineOf(S.caret);
      var col = colOf(S.caret);
      var target = line + delta;
      if (target < 0) target = 0;
      if (target > lineCount() - 1) target = lineCount() - 1;
      moveCaret(offsetAt(target, col), extend);
    }

    input.addEventListener('keydown', onKeyDown);
    input.addEventListener('input', function () {
      var value = input.value;
      input.value = '';
      if (value) insertText(value);
    });
    input.addEventListener('blur', function () {
      input.classList.remove('show');
    });

    findInput.addEventListener('input', findRefresh);
    findInput.addEventListener('keydown', function (ev) {
      if (ev.key === 'Enter') {
        ev.preventDefault();
        if (ev.shiftKey) findFrom(S.anchor, true);
        else findFrom(S.caret, false);
      } else if (ev.key === 'Escape') {
        findBar.classList.remove('show');
        input.focus();
      }
    });
    replInput.addEventListener('keydown', function (ev) {
      if (ev.key === 'Enter') { ev.preventDefault(); replaceOne(); }
      else if (ev.key === 'Escape') { findBar.classList.remove('show'); input.focus(); }
    });
    gotoInput.addEventListener('keydown', function (ev) {
      if (ev.key === 'Enter') { ev.preventDefault(); gotoLine(); }
      else if (ev.key === 'Escape') { gotoBar.classList.remove('show'); input.focus(); }
    });
    caseBtn.addEventListener('click', function () {
      S.find.caseSensitive = !S.find.caseSensitive;
      caseBtn.classList.toggle('active', S.find.caseSensitive);
      findRefresh();
    });
    prevBtn.addEventListener('click', function () { findFrom(S.anchor > 0 ? S.anchor - 1 : docLen(), true); });
    nextBtn.addEventListener('click', function () { findFrom(S.caret, false); });
    replOneBtn.addEventListener('click', replaceOne);
    replAllBtn.addEventListener('click', replaceAll);
    closeFindBtn.addEventListener('click', function () { findBar.classList.remove('show'); input.focus(); });

    newBtn.addEventListener('click', function () {
      wasmNewDoc('untitled-' + (S.docs.length + 1) + '.txt', '');
      switchDoc(S.docs.length - 1);
      input.focus();
    });
    openBtn.addEventListener('click', function () { fileInput.click(); });
    saveBtn.addEventListener('click', saveCurrent);
    findBtn.addEventListener('click', function () { showFind('find'); });
    gotoBtn.addEventListener('click', function () { gotoBar.classList.add('show'); gotoInput.focus(); });
    themeBtn.addEventListener('click', function () {
      S.theme = S.theme === 'dark' ? 'light' : 'dark';
      draw();
      updateChrome();
    });

    /* mouse: click and drag select */
    var dragging = false;
    function offsetFromEvent(ev) {
      var r = canvas.getBoundingClientRect();
      var x = ev.clientX - r.left;
      var y = ev.clientY - r.top;
      var col = Math.floor((x - S.gutter) / CHAR_W);
      var line = S.firstLine + Math.floor(y / LINE_H);
      if (line < 0) line = 0;
      if (line > lineCount() - 1) line = lineCount() - 1;
      if (col < 0) col = 0;
      return offsetAt(line, col);
    }
    canvas.addEventListener('mousedown', function (ev) {
      dragging = true;
      input.focus();
      var off = offsetFromEvent(ev);
      S.caret = off;
      S.anchor = ev.shiftKey ? S.anchor : off;
      redraw();
      ev.preventDefault();
    });
    window.addEventListener('mousemove', onMouseMove);
    window.addEventListener('mouseup', onMouseUp);
    function onMouseMove(ev) {
      if (!dragging) return;
      S.caret = offsetFromEvent(ev);
      redraw();
    }
    function onMouseUp() {
      if (!dragging) return;
      dragging = false;
    }
    canvas.addEventListener('wheel', function (ev) {
      ev.preventDefault();
      S.firstLine += ev.deltaY > 0 ? 2 : -2;
      var maxFirst = Math.max(0, lineCount() - 1);
      if (S.firstLine < 0) S.firstLine = 0;
      if (S.firstLine > maxFirst) S.firstLine = maxFirst;
      draw();
    }, { passive: false });

    window.addEventListener('resize', onResize);
    function onResize() { measure(); redraw(); }

    rebuildTabs();
    measure();
    redraw();
    input.focus();

    handle = {
      wasm: e,
      state: S,
      redraw: redraw,
      text: docText,
      status: function () { return statusEl.textContent; },
      count: function () { return countEl.textContent; },
      cursor: function () { return { cursor: S.caret, anchor: S.anchor }; },
      setCaret: function (off) { S.caret = off; S.anchor = off; redraw(); },
      type: insertText,
      findBar: function (q) {
        findBar.classList.add('show');
        findInput.value = q;
        S.caret = 0;
        S.anchor = 0;
        findRefresh();
        return countEl.textContent;
      },
      findNext: function () { findFrom(S.caret, false); return countEl.textContent; },
      findPrev: function () { findFrom(S.anchor > 0 ? S.anchor - 1 : docLen(), true); return countEl.textContent; },
      replaceAll: function (q, r) {
        findBar.classList.add('show');
        findInput.value = q;
        replInput.value = r;
        replaceAll();
        return docText();
      },
      gotoLine: function (n) { gotoInput.value = String(n); gotoLine(); return lineOf(S.caret) + 1; },
      theme: function (name) { S.theme = name === 'light' ? 'light' : 'dark'; draw(); updateChrome(); return S.theme; },
      pixelHash: function () {
        var img = ctx.getImageData(0, 0, canvas.width, canvas.height).data;
        var h = 2166136261;
        for (var i = 0; i < img.length; i += 17) { h ^= img[i]; h = (h * 16777619) >>> 0; }
        return h >>> 0;
      },
      cleanup: function () {
        window.removeEventListener('resize', onResize);
        window.removeEventListener('mousemove', onMouseMove);
        window.removeEventListener('mouseup', onMouseUp);
      }
    };
    return handle;
  }

  function stop() {
    if (handle && handle.cleanup) handle.cleanup();
    handle = null;
  }

  window.CPCodeEditor = {
    mount: mount,
    stop: stop,
    current: function () { return handle; }
  };
})();
