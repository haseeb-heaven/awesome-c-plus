#!/usr/bin/env python3
"""End-to-end font fallback tests for cplus-browser.

Renders a page mixing Chinese, Japanese, Korean and symbol/emoji text and
checks that the non-Latin glyphs resolve from fallback faces (real ink,
distinct glyph shapes) instead of the primary face's .notdef tofu box.

Run: python3 -m pytest tests/cplus-browser/test_font_fallback.py
"""
import hashlib
import os
import shutil
import struct
import subprocess
import zlib

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
PAGE = os.path.join(HERE, "fixtures", "realworld", "cjk.html")


def _ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--debug"], check=True)


def _read_png(path):
    data = open(path, "rb").read()
    pos = 8
    idat = b""
    w = h = ct = None
    while pos < len(data):
        ln = struct.unpack(">I", data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if typ == b"IHDR":
            w, h, _bd, ct, _c, _f, _i = struct.unpack(">IIBBBBB", body)
        elif typ == b"IDAT":
            idat += body
    raw = zlib.decompress(idat)
    ch = {0: 1, 2: 3, 4: 2, 6: 4}[ct]
    stride = w * ch
    rows = []
    prev = bytearray(stride)
    p = 0
    for _ in range(h):
        ft = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        for i in range(stride):
            a = line[i - ch] if i >= ch else 0
            b = prev[i]
            c = prev[i - ch] if i >= ch else 0
            if ft == 1:
                line[i] = (line[i] + a) & 255
            elif ft == 2:
                line[i] = (line[i] + b) & 255
            elif ft == 3:
                line[i] = (line[i] + ((a + b) // 2)) & 255
            elif ft == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        rows.append(bytes(line))
        prev = line
    return w, h, ch, rows


def _dark(img, x, y):
    w, h, ch, rows = img
    r = rows[y]
    return r[x * ch] < 160 and r[x * ch + 1] < 160 and r[x * ch + 2] < 160


def _ink_bands(img):
    w, h, ch, rows = img
    bands = []
    for y in range(h):
        r = rows[y]
        has = any(r[x * ch] < 160 or r[x * ch + 1] < 160 or r[x * ch + 2] < 160
                  for x in range(w))
        if has:
            if bands and y == bands[-1][1] + 1:
                bands[-1][1] = y
            else:
                bands.append([y, y])
    return [tuple(b) for b in bands]


def _glyph_cells(img, y0, y1):
    """Split a text band into per-glyph column segments and return cell hashes."""
    w, h, ch, rows = img
    cols = []
    for x in range(w):
        has = any(_dark(img, x, y) for y in range(y0, y1 + 1))
        cols.append(has)
    cells = []
    start = None
    for x, has in enumerate(cols + [False]):
        if has and start is None:
            start = x
        elif not has and start is not None:
            cells.append((start, x - 1))
            start = None
    out = []
    for x0, x1 in cells:
        buf = bytearray()
        ink = 0
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                v = rows[y][x * ch]
                buf.append(v)
                if v < 160:
                    ink += 1
        out.append({"x0": x0, "x1": x1, "w": x1 - x0 + 1, "ink": ink,
                    "hash": hashlib.sha1(bytes(buf)).hexdigest()})
    return out


def _host_has_cjk_font():
    """True when the host has a system font that covers Chinese.

    The browser resolves glyphs from the same font directories the shim walks
    (/usr/share/fonts etc). A minimal Linux image often ships only DejaVu, so
    every CJK code point falls back to .notdef and there is no fallback face
    to verify.
    """
    fc_list = shutil.which("fc-list")
    if fc_list:
        try:
            p = subprocess.run([fc_list, ":lang=zh", "file"], capture_output=True, text=True,
                               timeout=30)
            if p.returncode == 0:
                return bool(p.stdout.strip())
        except (OSError, subprocess.SubprocessError):
            pass
    dirs = ["/usr/share/fonts", "/usr/local/share/fonts",
            os.path.expanduser("~/.local/share/fonts"), os.path.expanduser("~/.fonts"),
            "/Library/Fonts", "/System/Library/Fonts",
            "/System/Library/Fonts/Supplemental"]
    hints = ("cjk", "hans", "hant", "hiragino", "pingfang", "songti", "heiti",
             "wqy", "wenquanyi", "uming", "ukai", "mincho", "simsun", "simhei",
             "msyh", "arialuni", "hanazono", "malgun", "nanum", "ipa")
    for d in dirs:
        for root, _dirs, files in os.walk(d):
            for name in files:
                low = name.lower()
                if low.endswith((".ttf", ".ttc", ".otf", ".otc")) and any(h in low for h in hints):
                    return True
    return False


@pytest.fixture(scope="module")
def cjk_image(tmp_path_factory):
    if not _host_has_cjk_font():
        pytest.skip("no CJK-capable system font installed on this host")
    _ensure_built()
    out = os.path.join(tmp_path_factory.mktemp("fontfallback"), "cjk.png")
    p = subprocess.run([BIN, "render", PAGE, "--width", "1200", "--height", "800",
                        "-o", out], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    return _read_png(out)


def test_cjk_and_symbol_bands_render_real_glyphs(cjk_image):
    bands = _ink_bands(cjk_image)
    assert len(bands) >= 4, f"expected Chinese/Japanese/Korean/symbol lines, got {bands}"
    # first three bands are CJK; each must show several distinct glyph shapes
    # (tofu boxes from the primary face would all hash identically)
    for idx, label in enumerate(("Chinese", "Japanese", "Korean")):
        y0, y1 = bands[idx]
        cells = _glyph_cells(cjk_image, y0, y1)
        assert len(cells) >= 4, (label, [(c["x0"], c["x1"]) for c in cells])
        shapes = {c["hash"] for c in cells}
        assert len(shapes) >= 4, f"{label} line has repeated tofu-like glyphs: {len(shapes)} shapes"
        for c in cells:
            assert c["ink"] >= 8, (label, c)
            # hollow .notdef squares cover only a thin outline of their bbox
            assert c["ink"] / float(c["w"] * (y1 - y0 + 1)) > 0.05, (label, c)
    # symbol/emoji line renders distinct fallback glyphs too
    y0, y1 = bands[3]
    cells = _glyph_cells(cjk_image, y0, y1)
    glyph_cells = [c for c in cells if c["ink"] >= 8]
    assert len(glyph_cells) >= 3, [(c["x0"], c["x1"], c["ink"]) for c in cells]
    assert len({c["hash"] for c in glyph_cells}) >= 3, "symbol glyphs collapsed to one shape"


def test_cjk_text_uses_fallback_face_not_tofu(cjk_image):
    # The Chinese line should be wider than a single tofu box and contain
    # many ink pixels spread across the line.
    bands = _ink_bands(cjk_image)
    y0, y1 = bands[0]
    cells = _glyph_cells(cjk_image, y0, y1)
    total_ink = sum(c["ink"] for c in cells)
    assert total_ink > 400, total_ink
    span = cells[-1]["x1"] - cells[0]["x0"] + 1
    assert span > 120, span
