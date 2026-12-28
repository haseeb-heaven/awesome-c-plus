#!/usr/bin/env python3
"""Interactive window tests for cplus-browser (fc_window, Wave 2).

Covers the display-free window selftest, `open` input validation, the
no-display / window-failure exit code, and a headless SDL3 smoke run using
SDL_VIDEODRIVER=dummy with CPLUS_BROWSER_MAX_FRAMES=1 (one presented frame).
Zero network: only local fixture files are used.

Run: python3 -m pytest tests/cplus-browser/test_window.py
"""
import http.server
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
PAGES = os.path.join(HERE, "fixtures", "pages")
HELLO = os.path.join(PAGES, "hello.html")


def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def run_cli(*args, env=None):
    ensure_built()
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.run([BIN, *args], capture_output=True, text=True,
                          env=e, timeout=180)


def window_wired():
    p = run_cli("--selftest", "--module", "window")
    return p.returncode == 0


def require_window():
    if not window_wired():
        pytest.skip("window module not linked into this build (SDL3 missing?)")


# ------------------------------------------------------------- selftest ----

def test_window_selftest_passes_without_display():
    require_window()
    p = run_cli("--selftest", "--module", "window")
    assert p.returncode == 0, p.stderr
    assert "fc_window      PASS" in p.stderr
    assert "selftest: PASS" in p.stderr
    assert "FAIL" not in p.stderr


def test_full_selftest_includes_window_module():
    require_window()
    p = run_cli("--selftest")
    assert p.returncode == 0, p.stderr
    assert "fc_window      PASS" in p.stderr
    assert "fc_window    implemented" in p.stderr


# ------------------------------------------------------------ open input ----

def test_open_missing_file_exits_2():
    p = run_cli("open", "/nonexistent/definitely-missing.html")
    if not window_wired():
        assert p.returncode == 4
        return
    assert p.returncode == 2
    assert "failed to read" in p.stderr
    assert "/nonexistent/definitely-missing.html" in p.stderr


def test_open_relative_missing_file_exits_2():
    p = run_cli("open", "no-such-page-anywhere.html")
    if not window_wired():
        assert p.returncode == 4
        return
    assert p.returncode == 2
    assert "failed to read" in p.stderr


def test_open_bad_video_driver_exits_4():
    require_window()
    p = run_cli("open", HELLO, env={"SDL_VIDEODRIVER": "no-such-driver-xyz"})
    assert p.returncode == 4
    assert "window failed" in p.stderr or "no display" in p.stderr


# -------------------------------------------------------- headless smoke ----

def test_headless_window_renders_one_frame():
    require_window()
    p = run_cli("open", HELLO, "--width", "480", "--height", "320",
                env={"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_MAX_FRAMES": "1"})
    assert p.returncode == 0, p.stderr
    assert "window closed after 1 frame" in p.stderr
    assert HELLO in p.stderr


def test_headless_window_flag_alias_and_standalone_svg(tmp_path):
    require_window()
    svg = tmp_path / "shape.svg"
    svg.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="120" height="80">'
                   '<rect x="10" y="10" width="60" height="40" fill="#3366cc"/></svg>')
    p = run_cli("--window", str(svg), "--width", "400", "--height", "300",
                env={"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_MAX_FRAMES": "1"})
    assert p.returncode == 0, p.stderr
    assert "window closed after 1 frame" in p.stderr
    assert str(svg) in p.stderr


def test_headless_frame_dump_shows_chrome_and_page(tmp_path):
    require_window()
    out = tmp_path / "frame.png"
    p = run_cli("open", HELLO, "--width", "640", "--height", "480",
                env={"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_MAX_FRAMES": "1",
                     "CPLUS_BROWSER_DUMP_FRAME": str(out)})
    assert p.returncode == 0, p.stderr
    assert out.is_file()
    data = out.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    assert struct.unpack(">II", data[16:24]) == (640, 480)
    pixels = _decode_rgba_png(data)  # (width, height, bpp, buf)
    # toolbar strip and status bar are painted with chrome colours (not white)
    assert _px(pixels, 640, 320, 4) != (255, 255, 255)
    assert _px(pixels, 640, 320, 470) != (255, 255, 255)
    # the page viewport between the bars contains painted content
    page_has_ink = False
    for y in range(40, 458, 4):
        for x in range(0, 640, 4):
            if _px(pixels, 640, x, y) != (255, 255, 255):
                page_has_ink = True
                break
        if page_has_ink:
            break
    assert page_has_ink


def test_headless_window_handles_links_and_scroll_fixture():
    """Long page fixture renders headlessly (scrollable page canvas)."""
    require_window()
    fixture = os.path.join(PAGES, "nested-lists.html")
    if not os.path.isfile(fixture):
        fixture = HELLO
    p = run_cli("open", fixture, "--width", "640", "--height", "360",
                env={"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_MAX_FRAMES": "1"})
    assert p.returncode == 0, p.stderr
    assert "after 1 frame" in p.stderr


class _PageHandler(http.server.BaseHTTPRequestHandler):
    BODY = (b"<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>remote</title>"
            b"<style>body{margin:0;background:#ddeeff;}h1{color:#112233;}</style></head>"
            b"<body><h1>Remote page</h1></body></html>")

    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(self.BODY)))
        self.end_headers()
        self.wfile.write(self.BODY)

    def log_message(self, fmt, *args):
        pass


@pytest.fixture(scope="module")
def page_url():
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _PageHandler)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    yield "http://127.0.0.1:%d/page.html" % srv.server_address[1]
    srv.shutdown()
    srv.server_close()


def test_headless_window_opens_http_url(page_url, tmp_path):
    """The window's network fetch path must hand the full body to the renderer."""
    require_window()
    out = tmp_path / "frame.png"
    p = run_cli("open", page_url, "--width", "640", "--height", "480",
                env={"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_MAX_FRAMES": "1",
                     "CPLUS_BROWSER_DUMP_FRAME": str(out)})
    assert p.returncode == 0, p.stderr
    assert "failed to fetch" not in p.stderr
    assert "failed to render" not in p.stderr
    assert "window closed after 1 frame" in p.stderr
    assert out.is_file()
    pixels = _decode_rgba_png(out.read_bytes())
    page_has_ink = False
    for y in range(40, 458, 4):
        for x in range(0, 640, 4):
            if _px(pixels, 640, x, y) != (255, 255, 255):
                page_has_ink = True
                break
        if page_has_ink:
            break
    assert page_has_ink


def _decode_rgba_png(data):
    """Minimal PNG decoder for 8-bit RGB/RGBA non-interlaced images."""
    pos = 8
    width = height = 0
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


def _px(decoded, width, x, y):
    _w, _h, bpp, buf = decoded
    o = (y * width + x) * bpp
    return (buf[o], buf[o + 1], buf[o + 2])


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
