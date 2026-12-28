#!/usr/bin/env python3
"""Subresource loading tests for cplus-browser (external CSS, @import,
images, budget, window path).

Starts a loopback HTTP server serving an external stylesheet, an @import
chain, a CSS background image and PNG images; asserts the rendered page is
styled and that the fetched image pixels are painted.  Zero external
network: everything binds 127.0.0.1.

Run: python3 -m pytest tests/cplus-browser/test_subres.py
"""
import base64
import http.server
import json
import os
import struct
import subprocess
import sys
import threading
import zlib

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")


def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def run_cli(*args, env=None):
    ensure_built()
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run([BIN, *args], capture_output=True, text=True, env=e, timeout=180)


def solid_png(w, h, rgb):
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def decode_rgba_png(data):
    pos = 8
    width = height = 0
    bpp = 4
    idat = b""
    while pos < len(data):
        length, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, depth, color = struct.unpack(">IIBB", chunk[:10])
            assert depth == 8 and color in (2, 6), (depth, color)
            bpp = 4 if color == 6 else 3
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
    raw = zlib.decompress(idat)
    stride = width * bpp
    out = bytearray()
    prev = bytearray(stride)
    p = 0
    for _y in range(height):
        ftype = raw[p]
        row = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for i in range(stride):
            a = row[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if ftype == 1:
                row[i] = (row[i] + a) & 0xFF
            elif ftype == 2:
                row[i] = (row[i] + b) & 0xFF
            elif ftype == 3:
                row[i] = (row[i] + ((a + b) >> 1)) & 0xFF
            elif ftype == 4:
                pa = abs(b - c)
                pb = abs(a - c)
                pc = abs(a + b - 2 * c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        out.extend(row)
        prev = row
    return width, height, bpp, bytes(out)


def count_pixels(path, rgb, tol=0):
    data = open(path, "rb").read()
    w, h, bpp, buf = decode_rgba_png(data)
    n = 0
    for y in range(h):
        base = y * w * bpp
        for x in range(w):
            o = base + x * bpp
            if (abs(buf[o] - rgb[0]) <= tol and abs(buf[o + 1] - rgb[1]) <= tol and
                    abs(buf[o + 2] - rgb[2]) <= tol):
                n += 1
    return n


ORANGE = solid_png(8, 8, (255, 128, 0))
DATA_URI = "data:image/png;base64," + base64.b64encode(ORANGE).decode()

PAGE_HTML = b"""<!doctype html><html><head><meta charset="utf-8">
<link rel="stylesheet" href="css/main.css">
<style>@import url("css/inline.css");</style>
</head><body style="margin:0">
<h1 class="headline">Hello</h1>
<div class="block"></div>
<div class="imported"></div>
<div class="backdrop"></div>
<img src="img/photo.png" width="40" height="40">
</body></html>"""

PLAIN_HTML = b"""<!doctype html><html><head><meta charset="utf-8"></head>
<body style="margin:0;background:#ffffff">
<h1 class="headline">Hello</h1>
<div class="block"></div>
<div class="imported"></div>
<div class="backdrop"></div>
<img src="img/photo.png" width="40" height="40">
</body></html>"""

MAIN_CSS = b"""@import "imported.css";
body { background-color: rgb(255, 255, 0); }
.block { width: 80px; height: 60px; background-color: rgb(0, 0, 255); }
.backdrop { width: 40px; height: 40px; background-image: url("../img/tile.png"); }
"""

IMPORTED_CSS = b".imported { width: 50px; height: 50px; background-color: rgb(0, 200, 0); }\n"
INLINE_CSS = b".block { border-left: 20px solid rgb(128, 0, 128); }\n"

MEDIA_HTML = b"""<!doctype html><html><head>
<link rel="stylesheet" media="print" href="print.css">
</head><body style="margin:0;background:#ffffff"><p>media</p></body></html>"""
PRINT_CSS = b"body { background-color: rgb(0, 0, 0); }\n"

SRCSET_HTML = ("""<!doctype html><html><body style="margin:0;background:#fff">
<img src="img/photo.png" srcset="img/tile.png 1x, img/photo.png 2x" width="32" height="32">
<img src="%s" width="32" height="32">
</body></html>""" % DATA_URI).encode()

MISSING_HTML = b"""<!doctype html><html><head>
<link rel="stylesheet" href="nope/absent.css">
</head><body><img src="nope/absent.png" width="20" height="20"></body></html>"""

FONT_HTML = b"""<!doctype html><html><head><style>
@font-face { font-family: "SubresTestFont"; src: url("fonts/arial.ttf") format("truetype"); }
body { font-family: "SubresTestFont"; color: rgb(12, 34, 56); }
</style></head><body>Hello webfont</body></html>"""

ASSETS = {
    "/page.html": ("text/html; charset=utf-8", PAGE_HTML),
    "/plain.html": ("text/html; charset=utf-8", PLAIN_HTML),
    "/media.html": ("text/html; charset=utf-8", MEDIA_HTML),
    "/srcset.html": ("text/html; charset=utf-8", SRCSET_HTML),
    "/missing.html": ("text/html; charset=utf-8", MISSING_HTML),
    "/font.html": ("text/html; charset=utf-8", FONT_HTML),
    "/css/main.css": ("text/css", MAIN_CSS),
    "/css/imported.css": ("text/css", IMPORTED_CSS),
    "/css/inline.css": ("text/css", INLINE_CSS),
    "/print.css": ("text/css", PRINT_CSS),
    "/img/photo.png": ("image/png", solid_png(16, 16, (255, 0, 255))),
    "/img/tile.png": ("image/png", solid_png(16, 16, (0, 255, 255))),
}


SYSTEM_TTF = "/System/Library/Fonts/Supplemental/Arial.ttf"
if os.path.isfile(SYSTEM_TTF):
    ASSETS["/fonts/arial.ttf"] = ("font/ttf", open(SYSTEM_TTF, "rb").read())


class _Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        entry = ASSETS.get(self.path)
        if entry is None:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        ctype, body = entry
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, fmt, *args):
        pass


@pytest.fixture(scope="module")
def site():
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    yield "http://127.0.0.1:%d" % srv.server_address[1]
    srv.shutdown()
    srv.server_close()


def _render(url, out, *extra, env=None):
    args = ["render", url, "--width", "400", "--height", "300", "-o", str(out), *extra]
    p = run_cli(*args, env=env)
    assert p.returncode == 0, p.stderr
    return p


def test_external_css_import_and_images_render(site, tmp_path):
    styled = tmp_path / "styled.png"
    plain = tmp_path / "plain.png"
    p = _render(site + "/page.html", styled)
    _render(site + "/plain.html", plain)
    assert "failed" not in p.stderr
    assert styled.read_bytes() != plain.read_bytes()
    # external stylesheet: yellow body + blue block (imported border adds purple)
    assert count_pixels(styled, (255, 255, 0)) > 20000
    assert count_pixels(styled, (0, 0, 255)) > 1000
    # @import inside main.css
    assert count_pixels(styled, (0, 200, 0)) > 1000
    # @import inside inline <style>
    assert count_pixels(styled, (128, 0, 128)) > 500
    # CSS background-image resolved relative to css/main.css
    assert count_pixels(styled, (0, 255, 255)) > 500
    # <img src>: decoded bitmap painted at layout size
    assert count_pixels(styled, (255, 0, 255)) > 1000
    assert count_pixels(plain, (255, 255, 0)) == 0


def test_media_attribute_skips_non_matching_stylesheet(site, tmp_path):
    out = tmp_path / "media.png"
    p = _render(site + "/media.html", out)
    assert "subresource skipped (media print)" in p.stderr
    # body stays white (print stylesheet not applied)
    assert count_pixels(out, (0, 0, 0)) < 500


def test_srcset_and_data_uri_images(site, tmp_path):
    out = tmp_path / "srcset.png"
    _render(site + "/srcset.html", out)
    assert count_pixels(out, (0, 255, 255)) > 500   # first srcset candidate
    assert count_pixels(out, (255, 128, 0)) > 500   # data: URI image


def test_subresource_budget_reports_skipped_loads(site, tmp_path):
    out = tmp_path / "budget.png"
    p = _render(site + "/page.html", out, env={"CPLUS_BROWSER_MAX_SUBRES": "1"})
    assert "subresource skipped (budget 1 exhausted)" in p.stderr


def test_failed_subresources_are_non_fatal(site, tmp_path):
    out = tmp_path / "missing.png"
    p = _render(site + "/missing.html", out)
    assert "subresource failed" in p.stderr
    assert out.is_file()


def test_font_face_is_fetched_and_registered(site, tmp_path):
    if not os.path.isfile(SYSTEM_TTF):
        pytest.skip("no system TrueType font available for the @font-face fixture")
    out = tmp_path / "font.png"
    p = _render(site + "/font.html", out)
    assert "font loaded: SubresTestFont" in p.stderr
    assert out.is_file()


def test_local_file_page_loads_relative_css_and_image(tmp_path):
    page_dir = tmp_path / "localsite"
    (page_dir / "img").mkdir(parents=True)
    (page_dir / "style.css").write_text(
        "body{background:rgb(10,20,30);}.box{width:50px;height:50px;"
        "background-image:url(img/local.png);}\n")
    (page_dir / "img" / "local.png").write_bytes(solid_png(12, 12, (250, 200, 10)))
    html = page_dir / "index.html"
    html.write_text('<!doctype html><html><head><link rel="stylesheet" href="style.css">'
                    '</head><body style="margin:0"><div class="box"></div></body></html>')
    out = tmp_path / "local.png"
    _render(str(html), out)
    assert count_pixels(out, (10, 20, 30)) > 1000
    assert count_pixels(out, (250, 200, 10)) > 500


def test_headless_window_applies_external_css(site, tmp_path):
    p = run_cli("--selftest", "--module", "window")
    if p.returncode != 0:
        pytest.skip("window module not linked into this build (SDL3 missing?)")
    out = tmp_path / "frame.png"
    p = run_cli("open", site + "/page.html", "--width", "400", "--height", "300",
                env={"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_MAX_FRAMES": "1",
                     "CPLUS_BROWSER_DUMP_FRAME": str(out)})
    assert p.returncode == 0, p.stderr
    assert "window closed after 1 frame" in p.stderr
    assert out.is_file()
    # yellow body background visible inside the window frame
    assert count_pixels(out, (255, 255, 0)) > 5000


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
