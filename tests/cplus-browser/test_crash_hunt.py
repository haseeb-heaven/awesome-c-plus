#!/usr/bin/env python3
"""Crash regressions for cplus-browser (real-site stress-test findings).

Covers three failures found while rendering popular sites:

  * image decode ownership — the JPEG decoder returned the stb_image buffer
    directly, so `fc_image_bitmap_drop` freed an address the C+ runtime had
    already retired after a previous PNG decode (Wikipedia double free).
  * JS/CSS byte narrowing — non-ASCII escapes and Unicode byte writes tripped
    the runtime's value-changing narrowing check (BBC, apple.com).
  * long @media previews — pointer arithmetic past a pointer parameter's
    synthetic extent aborted in `fc_css_media.cp` (github.com).

Zero external network: the image test binds a loopback HTTP server, the
other two render saved fixtures.

Run: python3 -m pytest tests/cplus-browser/test_crash_hunt.py
"""
import http.server
import os
import struct
import subprocess
import threading
import zlib

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
REGRESSIONS = os.path.join(HERE, "fixtures", "regressions")


def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def run_cli(*args, timeout=120):
    ensure_built()
    return subprocess.run([BIN, *args], capture_output=True, text=True, timeout=timeout)


def png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    assert head[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    return struct.unpack(">II", head[16:24])


def solid_png(w, h, rgb):
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def _is_stub(stderr):
    return "not wired yet" in stderr


@pytest.mark.parametrize("fixture", ["long-media-query.html", "js-unicode-bytes.html"])
def test_regression_fixture_renders_without_runtime_error(tmp_path, fixture):
    out = tmp_path / (fixture + ".png")
    p = run_cli("render", os.path.join(REGRESSIONS, fixture),
                "--width", "800", "--height", "600", "-o", str(out))
    if _is_stub(p.stderr):
        pytest.skip("renderer stub build")
    assert p.returncode == 0, p.stderr
    assert "C+ runtime error" not in p.stderr
    assert "double free" not in p.stderr
    assert "out-of-bounds pointer formation" not in p.stderr
    assert "implicit integer conversion" not in p.stderr
    w, h = png_size(str(out))
    assert w == 800 and h >= 600, (w, h)


PAGE_HTML = b"""<!doctype html>
<html><head><meta charset="utf-8"></head>
<body style="margin:0">
<img src="img/a.png"><img src="img/b.png"><img src="img/photo.jpg">
</body></html>"""


class _ImageHandler(http.server.BaseHTTPRequestHandler):
    assets = {}

    def do_GET(self):
        entry = self.assets.get(self.path)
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

    def log_message(self, *args):  # keep pytest output clean
        pass


def test_png_then_jpeg_images_render_without_double_free(tmp_path):
    ensure_built()
    jpeg = open(os.path.join(REGRESSIONS, "photo.jpg"), "rb").read()
    # Same shape as the Wikipedia thumbnails that triggered the crash: two
    # PNGs decoded first, then a JPEG whose 8x8 stb buffer lands on a freed
    # pixel buffer address (matching sizes make the reuse deterministic).
    a = solid_png(8, 8, (255, 0, 0))
    b = solid_png(8, 8, (0, 255, 0))
    handler = type("H", (_ImageHandler,), {
        "assets": {
            "/page.html": ("text/html; charset=utf-8", PAGE_HTML),
            "/img/a.png": ("image/png", a),
            "/img/b.png": ("image/png", b),
            "/img/photo.jpg": ("image/jpeg", jpeg),
        }
    })
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    try:
        out = tmp_path / "images.png"
        # Freed-address reuse depends on the allocator, so repeat the render a
        # few times: the unfixed decoder failed on most runs.
        for _ in range(5):
            p = run_cli("render", "http://127.0.0.1:%d/page.html" % port,
                        "--width", "1200", "--height", "900", "-o", str(out))
            assert p.returncode == 0, p.stderr
            assert "double free" not in p.stderr
            assert "C+ runtime error" not in p.stderr
        w, h = png_size(str(out))
        assert w == 1200 and h >= 900, (w, h)
        assert os.path.getsize(str(out)) > 1000
    finally:
        srv.shutdown()
        srv.server_close()
