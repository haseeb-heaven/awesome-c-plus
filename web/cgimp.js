/*
 * cgimp.js — browser harness for the cgimp wasm image editor.
 *
 * The C+ editor core (cgimp_doc.hp: layers, selections, brush strokes, fill,
 * filters, geometry, 16-step history) is compiled to web/wasm/cgimp.wasm by
 * web/build-wasm.sh. This file draws the editor chrome (tools, palette, layer
 * list, filter buttons) and drives the exported cp_* entry points; pixels go
 * in/out as RGBA buffers (canvas ImageData), and Export PNG encodes the
 * composite with the browser's PNG encoder.
 */
(function () {
  'use strict';

  var TOOLS = [
    { id: 'brush', label: 'Brush', key: 'B' },
    { id: 'pencil', label: 'Pencil', key: 'N' },
    { id: 'eraser', label: 'Eraser', key: 'E' },
    { id: 'rect', label: 'Rect', key: 'R' },
    { id: 'lasso', label: 'Lasso', key: 'L' },
    { id: 'fill', label: 'Fill', key: 'G' },
    { id: 'crop', label: 'Crop', key: 'C' }
  ];

  var PALETTE = [
    '#1b1f2a', '#ffffff', '#ff5c5c', '#ff9f43', '#ffe066', '#51cf66',
    '#33d6e0', '#4dabf7', '#9b7bff', '#ff8ad8', '#8a5a44', '#7a869a'
  ];

  var FILTERS = [
    { label: 'Blur', which: 0, a: 2.5, b: 0, c: 0, title: 'Gaussian blur σ=2.5 (honours selection)' },
    { label: 'Sharpen', which: 1, a: 1.0, b: 0, c: 0, title: 'Unsharp-mask sharpen' },
    { label: 'Grayscale', which: 4, a: 0, b: 0, c: 0, title: 'BT.601 grayscale' },
    { label: 'Invert', which: 5, a: 0, b: 0, c: 0, title: 'Invert colours' },
    { label: 'Contrast', which: 7, a: 0.25, b: 0, c: 0, title: 'Contrast +25%' },
    { label: 'Brightness', which: 6, a: 0.12, b: 0, c: 0, title: 'Brightness +12%' },
    { label: 'Threshold', which: 3, a: 128, b: 0, c: 0, title: 'Threshold at 128' }
  ];

  var handle = null;
  var lastExport = null;

  function decodeB64(b64) {
    var bin = atob(b64);
    var out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }

  function hexToRgb(hex) {
    var h = hex.replace('#', '');
    return [parseInt(h.slice(0, 2), 16), parseInt(h.slice(2, 4), 16), parseInt(h.slice(4, 6), 16)];
  }

  function cstr(e, ptr) {
    if (!ptr) return '';
    var mem = new Uint8Array(e.memory.buffer);
    var end = ptr;
    while (mem[end]) end++;
    return new TextDecoder().decode(mem.slice(ptr, end));
  }

  function el(tag, cls, text) {
    var n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined) n.textContent = text;
    return n;
  }

  async function mount(body, opts) {
    stop();
    opts = opts || {};
    var b64 = (window.CP_WASM_B64 || {})['cgimp'];
    if (!b64) throw new Error('missing wasm bundle entry for cgimp');
    var mod = await WebAssembly.instantiate(decodeB64(b64), {
      env: { now_ms: function () { return performance.now(); } }
    });
    var e = mod.instance.exports;
    e.cp_init();

    var state = {
      tool: 'brush',
      color: '#ff5c5c',
      size: 16,
      canvasW: 0,
      canvasH: 0,
      drag: null,
      lassoPts: [],
      busy: false
    };

    var root = el('div', 'cgimp');
    var toolsBar = el('div', 'cgimp-tools');
    var paletteBar = el('div', 'cgimp-palette');
    var wrap = el('div', 'cgimp-wrap');
    var canvasWrap = el('div', 'cgimp-canvas-wrap');
    var canvas = el('canvas', 'cgimp-canvas');
    canvas.width = 640; canvas.height = 420;
    canvas.tabIndex = 0;
    canvasWrap.appendChild(canvas);
    var panel = el('aside', 'cgimp-panel');
    var status = el('div', 'cgimp-status');
    var toast = el('div', 'cgimp-toast');

    toolsBar.appendChild(el('span', 'cgimp-group-label', 'Tools'));
    var toolButtons = {};
    TOOLS.forEach(function (t) {
      var b = el('button', 'cgimp-btn', t.label);
      b.type = 'button';
      b.title = t.label + ' (' + t.key + ')';
      b.addEventListener('click', function () {
        state.tool = t.id;
        syncTools();
        refresh();
      });
      toolButtons[t.id] = b;
      toolsBar.appendChild(b);
    });
    toolsBar.appendChild(el('span', 'cgimp-group-label', 'Size'));
    var sizeLabel = el('span', 'cgimp-size-label', String(state.size));
    var sizeInput = el('input', 'cgimp-size');
    sizeInput.type = 'range';
    sizeInput.min = '1';
    sizeInput.max = '80';
    sizeInput.value = String(state.size);
    sizeInput.addEventListener('input', function () {
      state.size = parseInt(sizeInput.value, 10) || 1;
      sizeLabel.textContent = String(state.size);
    });
    toolsBar.appendChild(sizeInput);
    toolsBar.appendChild(sizeLabel);

    paletteBar.appendChild(el('span', 'cgimp-group-label', 'Colour'));
    var swatches = {};
    PALETTE.forEach(function (hex) {
      var b = el('button', 'cgimp-swatch');
      b.type = 'button';
      b.style.background = hex;
      b.title = hex;
      b.addEventListener('click', function () {
        state.color = hex;
        syncPalette();
      });
      swatches[hex] = b;
      paletteBar.appendChild(b);
    });
    var colorInput = el('input', 'cgimp-color');
    colorInput.type = 'color';
    colorInput.value = state.color;
    colorInput.title = 'Custom colour';
    colorInput.addEventListener('input', function () {
      state.color = colorInput.value;
      syncPalette();
    });
    paletteBar.appendChild(colorInput);

    panel.appendChild(el('div', 'cgimp-panel-title', 'History'));
    var historyRow = el('div', 'cgimp-row');
    var undoBtn = el('button', 'cgimp-btn', 'Undo');
    undoBtn.type = 'button';
    undoBtn.addEventListener('click', function () { if (e.cp_undo()) refresh(); });
    var redoBtn = el('button', 'cgimp-btn', 'Redo');
    redoBtn.type = 'button';
    redoBtn.addEventListener('click', function () { if (e.cp_redo()) refresh(); });
    historyRow.appendChild(undoBtn);
    historyRow.appendChild(redoBtn);
    panel.appendChild(historyRow);

    panel.appendChild(el('div', 'cgimp-panel-title', 'Selection'));
    var selRow = el('div', 'cgimp-row');
    function addBtn(row, label, title, fn) {
      var b = el('button', 'cgimp-btn', label);
      b.type = 'button';
      b.title = title || label;
      b.addEventListener('click', function () { fn(); refresh(); });
      row.appendChild(b);
      return b;
    }
    addBtn(selRow, 'All', 'Select all (Ctrl+A)', function () { e.cp_select_all(); });
    addBtn(selRow, 'None', 'Deselect (Esc)', function () { e.cp_select_none(); });
    addBtn(selRow, 'Invert Sel', 'Invert selection (Ctrl+I)', function () { e.cp_select_invert(); });
    panel.appendChild(selRow);
    var selRow2 = el('div', 'cgimp-row');
    addBtn(selRow2, 'Fill Sel', 'Fill the selection with the current colour', function () {
      e.cp_set_color.apply(null, hexToRgb(state.color).concat([255]));
      e.cp_fill_selection();
    });
    addBtn(selRow2, 'Clear', 'Make the selection transparent', function () { e.cp_clear_selection(); });
    addBtn(selRow2, 'Crop Sel', 'Crop the canvas to the selection', function () { e.cp_crop_to_selection(); });
    panel.appendChild(selRow2);

    panel.appendChild(el('div', 'cgimp-panel-title', 'Filters'));
    var filterRow = el('div', 'cgimp-row cgimp-filters');
    FILTERS.forEach(function (f) {
      addBtn(filterRow, f.label, f.title, function () {
        e.cp_apply_filter(f.which, f.a, f.b, f.c);
      });
    });
    panel.appendChild(filterRow);

    panel.appendChild(el('div', 'cgimp-panel-title', 'Layers'));
    var layerList = el('div', 'cgimp-layers');
    panel.appendChild(layerList);
    var layerRow = el('div', 'cgimp-row');
    addBtn(layerRow, '+ Layer', 'Add a transparent layer above the active one', function () { e.cp_add_layer(); });
    addBtn(layerRow, 'Dup', 'Duplicate the active layer', function () { e.cp_duplicate_layer(); });
    addBtn(layerRow, 'Del', 'Delete the active layer', function () { e.cp_delete_layer(); });
    panel.appendChild(layerRow);
    var layerRow2 = el('div', 'cgimp-row');
    addBtn(layerRow2, 'Up', 'Raise the active layer', function () { e.cp_move_layer(1); });
    addBtn(layerRow2, 'Down', 'Lower the active layer', function () { e.cp_move_layer(-1); });
    addBtn(layerRow2, 'Merge', 'Merge the active layer down', function () { e.cp_merge_down(); });
    panel.appendChild(layerRow2);

    panel.appendChild(el('div', 'cgimp-panel-title', 'Document'));
    var docRow = el('div', 'cgimp-row');
    addBtn(docRow, 'Rot 90', 'Rotate 90° clockwise', function () { e.cp_rotate90(1); });
    addBtn(docRow, 'Flip H', 'Flip horizontally', function () { e.cp_flip(1); });
    addBtn(docRow, 'Flip V', 'Flip vertically', function () { e.cp_flip(0); });
    panel.appendChild(docRow);
    var fileRow = el('div', 'cgimp-row');
    addBtn(fileRow, 'Sample', 'Reload the bundled landscape sample', function () {
      if (window.CGIMP_SAMPLE_PNG) loadDataUrl(window.CGIMP_SAMPLE_PNG);
    });
    var fileInput = el('input', 'cgimp-file');
    fileInput.type = 'file';
    fileInput.accept = 'image/png,image/jpeg,image/bmp';
    fileInput.addEventListener('change', function () {
      var f = fileInput.files && fileInput.files[0];
      if (!f) return;
      var r = new FileReader();
      r.onload = function () { loadDataUrl(r.result); };
      r.readAsDataURL(f);
      fileInput.value = '';
    });
    var openBtn = el('button', 'cgimp-btn', 'Open');
    openBtn.type = 'button';
    openBtn.title = 'Open a PNG/JPEG/BMP from your computer';
    openBtn.addEventListener('click', function () { fileInput.click(); });
    fileRow.appendChild(openBtn);
    fileRow.appendChild(fileInput);
    var exportBtn = el('button', 'cgimp-btn cgimp-primary', 'Export PNG');
    exportBtn.type = 'button';
    exportBtn.title = 'Download the flattened document as cgimp-export.png';
    exportBtn.addEventListener('click', function () { exportPng(); });
    fileRow.appendChild(exportBtn);
    panel.appendChild(fileRow);

    wrap.appendChild(canvasWrap);
    wrap.appendChild(panel);
    root.appendChild(toolsBar);
    root.appendChild(paletteBar);
    root.appendChild(wrap);
    root.appendChild(status);
    root.appendChild(toast);
    body.appendChild(root);

    var ctx = canvas.getContext('2d');
    var imageData = null;

    function setToast(msg) {
      toast.textContent = msg;
      toast.classList.add('show');
      clearTimeout(state.toastTimer);
      state.toastTimer = setTimeout(function () { toast.classList.remove('show'); }, 2400);
    }

    function syncTools() {
      TOOLS.forEach(function (t) {
        toolButtons[t.id].classList.toggle('active', t.id === state.tool);
      });
      canvas.style.cursor = (state.tool === 'fill') ? 'cell' : 'crosshair';
    }

    function syncPalette() {
      Object.keys(swatches).forEach(function (hex) {
        swatches[hex].classList.toggle('active', hex.toLowerCase() === state.color.toLowerCase());
      });
      colorInput.value = state.color;
    }

    function renderLayers() {
      layerList.innerHTML = '';
      var n = e.cp_layer_count();
      var active = e.cp_active_layer();
      for (var i = n - 1; i >= 0; i--) {
        (function (idx) {
          var row = el('div', 'cgimp-layer' + (idx === active ? ' active' : ''));
          var eye = el('button', 'cgimp-eye' + (e.cp_layer_visible(idx) ? ' on' : ''));
          eye.type = 'button';
          eye.title = 'Toggle visibility';
          eye.textContent = e.cp_layer_visible(idx) ? '●' : '○';
          eye.addEventListener('click', function (ev) {
            ev.stopPropagation();
            e.cp_toggle_layer(idx);
            refresh();
          });
          row.appendChild(eye);
          row.appendChild(el('span', 'cgimp-layer-name', cstr(e, e.cp_layer_name(idx))));
          row.addEventListener('click', function () {
            e.cp_set_layer_active(idx);
            refresh();
          });
          layerList.appendChild(row);
        })(i);
      }
    }

    function updateStatus() {
      var selCount = e.cp_selection_count();
      var parts = [
        e.cp_w() + '×' + e.cp_h(),
        'layer ' + (e.cp_active_layer() + 1) + '/' + e.cp_layer_count(),
        state.tool,
        state.size + 'px'
      ];
      if (selCount > 0) parts.push('selection ' + selCount.toLocaleString() + ' px');
      status.textContent = parts.join('  ·  ');
      undoBtn.disabled = !e.cp_can_undo();
      redoBtn.disabled = !e.cp_can_redo();
      undoBtn.title = e.cp_can_undo() ? 'Undo ' + cstr(e, e.cp_undo_label()) : 'Nothing to undo';
      redoBtn.title = e.cp_can_redo() ? 'Redo ' + cstr(e, e.cp_redo_label()) : 'Nothing to redo';
    }

    function drawSelectionOverlay(w, h) {
      if (!e.cp_selection_active()) return;
      var selPtr = e.cp_sel_ptr();
      if (!selPtr) return;
      var mask = new Uint8Array(e.memory.buffer, selPtr, w * h);
      var groupA = [];
      var groupB = [];
      for (var y = 0; y < h; y++) {
        for (var x = 0; x < w; x++) {
          var idx = y * w + x;
          if (!mask[idx]) continue;
          var edge = x === 0 || y === 0 || x === w - 1 || y === h - 1 ||
            !mask[idx - 1] || !mask[idx + 1] || !mask[idx - w] || !mask[idx + w];
          if (!edge) continue;
          if (((x + y) & 4) === 0) groupA.push(x, y); else groupB.push(x, y);
        }
      }
      ctx.fillStyle = '#ffffff';
      for (var i = 0; i < groupA.length; i += 2) ctx.fillRect(groupA[i], groupA[i + 1], 1, 1);
      ctx.fillStyle = '#111111';
      for (var j = 0; j < groupB.length; j += 2) ctx.fillRect(groupB[j], groupB[j + 1], 1, 1);
    }

    function drawPreview() {
      var d = state.drag;
      if (!d) return;
      if (d.mode === 'rect' || d.mode === 'crop') {
        var x = Math.min(d.x0, d.x1), y = Math.min(d.y0, d.y1);
        var rw = Math.abs(d.x1 - d.x0) + 1, rh = Math.abs(d.y1 - d.y0) + 1;
        ctx.save();
        ctx.lineWidth = 1;
        ctx.strokeStyle = d.mode === 'crop' ? '#ffe066' : '#63d7ff';
        ctx.setLineDash([5, 4]);
        ctx.strokeRect(x + 0.5, y + 0.5, rw, rh);
        ctx.restore();
      } else if (d.mode === 'lasso' && state.lassoPts.length > 1) {
        ctx.save();
        ctx.lineWidth = 1;
        ctx.strokeStyle = '#63d7ff';
        ctx.setLineDash([5, 4]);
        ctx.beginPath();
        state.lassoPts.forEach(function (p, i) { if (i === 0) ctx.moveTo(p[0] + 0.5, p[1] + 0.5); else ctx.lineTo(p[0] + 0.5, p[1] + 0.5); });
        ctx.closePath();
        ctx.stroke();
        ctx.restore();
      }
    }

    function refresh() {
      var w = e.cp_w(), h = e.cp_h();
      if (w <= 0 || h <= 0) return;
      if (state.canvasW !== w || state.canvasH !== h) {
        canvas.width = w;
        canvas.height = h;
        canvas.style.aspectRatio = w + ' / ' + h;
        state.canvasW = w;
        state.canvasH = h;
        imageData = ctx.createImageData(w, h);
      }
      var fb = e.cp_fb();
      if (!fb) return;
      var rgba = new Uint8Array(e.memory.buffer, fb, w * h * 4);
      imageData.data.set(rgba);
      ctx.putImageData(imageData, 0, 0);
      drawSelectionOverlay(w, h);
      drawPreview();
      renderLayers();
      updateStatus();
    }

    function toDoc(ev) {
      var r = canvas.getBoundingClientRect();
      var cw = r.width || 1, ch = r.height || 1;
      var x = Math.floor((ev.clientX - r.left) * canvas.width / cw);
      var y = Math.floor((ev.clientY - r.top) * canvas.height / ch);
      if (x < 0) x = 0;
      if (y < 0) y = 0;
      if (x >= canvas.width) x = canvas.width - 1;
      if (y >= canvas.height) y = canvas.height - 1;
      return { x: x, y: y };
    }

    function applyPaint() {
      var rgb = hexToRgb(state.color);
      var soft = state.tool === 'pencil' ? 0 : 1;
      var erase = state.tool === 'eraser' ? 1 : 0;
      var size = state.tool === 'pencil' ? 1 : state.size;
      e.cp_set_paint(size, soft, erase, rgb[0], rgb[1], rgb[2], 255);
    }

    canvas.addEventListener('pointerdown', function (ev) {
      if (ev.button !== undefined && ev.button !== 0) return;
      ev.preventDefault();
      if (canvas.setPointerCapture) { try { canvas.setPointerCapture(ev.pointerId); } catch (err) {} }
      var p = toDoc(ev);
      if (state.tool === 'brush' || state.tool === 'pencil' || state.tool === 'eraser') {
        applyPaint();
        if (e.cp_begin_stroke(p.x, p.y)) state.drag = { mode: 'stroke' };
      } else if (state.tool === 'rect' || state.tool === 'crop') {
        state.drag = { mode: state.tool, x0: p.x, y0: p.y, x1: p.x, y1: p.y };
      } else if (state.tool === 'lasso') {
        e.cp_lasso_begin();
        e.cp_lasso_add(p.x + 0.5, p.y + 0.5);
        state.lassoPts = [[p.x, p.y]];
        state.drag = { mode: 'lasso' };
      } else if (state.tool === 'fill') {
        var rgb = hexToRgb(state.color);
        e.cp_set_color(rgb[0], rgb[1], rgb[2], 255);
        e.cp_fill_at(p.x, p.y);
        refresh();
      }
      if (state.drag && state.drag.mode !== 'stroke') refresh();
      else if (state.drag) refresh();
    });

    canvas.addEventListener('pointermove', function (ev) {
      if (!state.drag) return;
      ev.preventDefault();
      var p = toDoc(ev);
      var d = state.drag;
      if (d.mode === 'stroke') {
        e.cp_stroke_to(p.x + 0.5, p.y + 0.5);
        refresh();
      } else if (d.mode === 'rect' || d.mode === 'crop') {
        d.x1 = p.x; d.y1 = p.y;
        refresh();
      } else if (d.mode === 'lasso') {
        var last = state.lassoPts[state.lassoPts.length - 1];
        if (Math.abs(last[0] - p.x) + Math.abs(last[1] - p.y) >= 2) {
          state.lassoPts.push([p.x, p.y]);
          e.cp_lasso_add(p.x + 0.5, p.y + 0.5);
          refresh();
        }
      }
    });

    function finishDrag(ev) {
      if (!state.drag) return;
      if (ev && ev.preventDefault) ev.preventDefault();
      var p = ev ? toDoc(ev) : null;
      var d = state.drag;
      state.drag = null;
      if (d.mode === 'stroke') {
        e.cp_end_stroke();
      } else if (d.mode === 'rect') {
        if (p) { d.x1 = p.x; d.y1 = p.y; }
        e.cp_rect_select(d.x0, d.y0, d.x1, d.y1);
      } else if (d.mode === 'crop') {
        if (p) { d.x1 = p.x; d.y1 = p.y; }
        var x = Math.min(d.x0, d.x1), y = Math.min(d.y0, d.y1);
        var cw = Math.abs(d.x1 - d.x0) + 1, ch = Math.abs(d.y1 - d.y0) + 1;
        if (cw >= 4 && ch >= 4) e.cp_crop(x, y, cw, ch);
      } else if (d.mode === 'lasso') {
        if (p) e.cp_lasso_add(p.x + 0.5, p.y + 0.5);
        var got = e.cp_lasso_commit();
        state.lassoPts = [];
        if (got > 0) setToast('Lasso selection: ' + got.toLocaleString() + ' px');
      }
      refresh();
    }

    canvas.addEventListener('pointerup', finishDrag);
    canvas.addEventListener('pointercancel', finishDrag);
    canvas.addEventListener('pointerleave', function (ev) {
      if (state.drag && ev.buttons === 0) finishDrag(ev);
    });

    function onKey(ev) {
      if (ev.target && /INPUT|TEXTAREA|SELECT/.test(ev.target.tagName)) return;
      var k = (ev.key || '').toLowerCase();
      var ctrl = ev.ctrlKey || ev.metaKey;
      if (ctrl && k === 'z') { ev.preventDefault(); if (ev.shiftKey ? e.cp_redo() : e.cp_undo()) refresh(); return; }
      if (ctrl && k === 'y') { ev.preventDefault(); if (e.cp_redo()) refresh(); return; }
      if (ctrl && k === 'a') { ev.preventDefault(); e.cp_select_all(); refresh(); return; }
      if (ctrl && k === 'i') { ev.preventDefault(); e.cp_select_invert(); refresh(); return; }
      if (ctrl && k === 'd') { ev.preventDefault(); e.cp_select_none(); refresh(); return; }
      var map = { b: 'brush', n: 'pencil', e: 'eraser', r: 'rect', l: 'lasso', g: 'fill', c: 'crop' };
      if (!ctrl && map[k]) {
        state.tool = map[k];
        syncTools();
        refresh();
        return;
      }
      if (k === '[') {
        state.size = Math.max(1, state.size - 2);
        sizeInput.value = String(state.size);
        sizeLabel.textContent = String(state.size);
        updateStatus();
      } else if (k === ']') {
        state.size = Math.min(80, state.size + 2);
        sizeInput.value = String(state.size);
        sizeLabel.textContent = String(state.size);
        updateStatus();
      } else if (k === 'escape') {
        state.drag = null;
        state.lassoPts = [];
        e.cp_select_none();
        refresh();
      }
    }
    window.addEventListener('keydown', onKey);

    async function loadDataUrl(url) {
      try {
        var img = await new Promise(function (resolve, reject) {
          var im = new Image();
          im.onload = function () { resolve(im); };
          im.onerror = function () { reject(new Error('decode failed')); };
          im.src = url;
        });
        var w = img.naturalWidth || img.width, h = img.naturalHeight || img.height;
        if (!w || !h) return;
        var maxDim = 1600;
        var scale = Math.min(1, maxDim / Math.max(w, h));
        var ow = Math.max(1, Math.round(w * scale)), oh = Math.max(1, Math.round(h * scale));
        var off = document.createElement('canvas');
        off.width = ow; off.height = oh;
        var octx = off.getContext('2d');
        octx.drawImage(img, 0, 0, ow, oh);
        var data = octx.getImageData(0, 0, ow, oh);
        var bytes = ow * oh * 4;
        var ptr = e.cp_alloc(bytes);
        if (!ptr) { setToast('Out of memory loading image'); return; }
        new Uint8Array(e.memory.buffer, ptr, bytes).set(data.data);
        var ok = e.cp_load_rgba(ptr, ow, oh);
        e.cp_free(ptr);
        if (ok) {
          state.canvasW = 0;
          refresh();
          setToast('Loaded image ' + ow + '×' + oh);
        } else {
          setToast('Could not load image');
        }
      } catch (err) {
        setToast('Image load failed: ' + err.message);
      }
    }

    function exportPng() {
      var w = e.cp_w(), h = e.cp_h();
      var fb = e.cp_fb();
      if (!fb) return;
      var src = new Uint8Array(e.memory.buffer, fb, w * h * 4);
      var off = document.createElement('canvas');
      off.width = w; off.height = h;
      var octx = off.getContext('2d');
      var id = octx.createImageData(w, h);
      id.data.set(src);
      octx.putImageData(id, 0, 0);
      off.toBlob(function (blob) {
        if (!blob) { setToast('PNG export failed'); return; }
        var url = URL.createObjectURL(blob);
        var a = document.createElement('a');
        a.href = url;
        a.download = 'cgimp-export.png';
        document.body.appendChild(a);
        a.click();
        a.remove();
        setTimeout(function () { URL.revokeObjectURL(url); }, 5000);
        lastExport = { name: 'cgimp-export.png', width: w, height: h, bytes: blob.size };
        if (handle) handle.lastExport = lastExport;
        setToast('Exported ' + lastExport.name + ' (' + w + '×' + h + ', ' + Math.max(1, Math.round(blob.size / 1024)) + ' KB)');
      }, 'image/png');
    }

    handle = {
      wasm: e,
      canvas: canvas,
      refresh: refresh,
      exportPng: exportPng,
      loadDataUrl: loadDataUrl,
      lastExport: null,
      keyHandler: onKey,
      cleanup: function () { window.removeEventListener('keydown', onKey); }
    };
    syncTools();
    syncPalette();
    refresh();
    if (window.CGIMP_SAMPLE_PNG) await loadDataUrl(window.CGIMP_SAMPLE_PNG);
    return handle;
  }

  function stop() {
    if (handle && handle.cleanup) handle.cleanup();
    handle = null;
  }

  window.CPGimp = {
    mount: mount,
    stop: stop,
    current: function () { return handle; },
    getLastExport: function () { return lastExport; }
  };
})();
