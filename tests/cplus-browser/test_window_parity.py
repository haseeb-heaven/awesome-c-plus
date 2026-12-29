#!/usr/bin/env python3
"""Window-vs-CLI render parity tests for cplus-browser.

The SDL3 window (`open`) and the headless renderer (`render`) must produce the
same page pixels for the same URL and viewport.  Both paths decide standards
mode from the same gate: the document carries a viewport meta / external link
/ external script, or any subresource request was collected.  The window used
to bypass that gate and always laid pages out in the legacy compatibility
mode, so modern pages rendered unstyled in the window while the CLI matched
the real site.

Each case serves the page over loopback HTTP (relative stylesheets fetched as
subresources, like the live sites), renders it with `render` and headlessly
with `open` + CPLUS_BROWSER_DUMP_FRAME (SDL_VIDEODRIVER=dummy), then compares
the window frame's page region (below the 38 px toolbar, above the 22 px
status bar) with the top-left crop of the CLI image.  Zero external network.

Run: python3 -m pytest tests/cplus-browser/test_window_parity.py
"""
import functools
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
PAGES = os.path.join(HERE, "fixtures", "pages")
REALWORLD = os.path.join(HERE, "fixtures", "realworld")

TOOLBAR_H = 38
STATUS_H = 22
WIDTH = 900
PAGE_HEIGHT = 580  # the window's page viewport; the frame is PAGE_HEIGHT + chrome
FRAME_HEIGHT = PAGE_HEIGHT + TOOLBAR_H + STATUS_H


def _ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def _window_wired():
    _ensure_built()
    p = subprocess.run([BIN, "--selftest", "--module", "window"],
                       capture_output=True, text=True, timeout=180)
    return p.returncode == 0


def _read_png(path):
    """Minimal PNG decoder for 8-bit RGB/RGBA non-interlaced images."""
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


class _QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass


@pytest.fixture(scope="module")
def site():
    """Loopback HTTP server rooted at the real-world fixtures."""
    handler = functools.partial(_QuietHandler, directory=REALWORLD)
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    yield "http://127.0.0.1:%d/" % srv.server_address[1]
    srv.shutdown()
    srv.server_close()


@pytest.fixture(scope="module")
def render_pair(tmp_path_factory):
    _ensure_built()
    out_dir = tmp_path_factory.mktemp("parity")

    def run(url, name, width=WIDTH, page_height=PAGE_HEIGHT):
        # same viewport: the window frame adds the toolbar and status bar on top
        # of the page viewport, so the CLI renders the page viewport alone.
        cli_png = os.path.join(out_dir, name + "-cli.png")
        frame_png = os.path.join(out_dir, name + "-frame.png")
        p = subprocess.run(
            [BIN, "render", url, "--width", str(width), "--height", str(page_height),
             "-o", cli_png], capture_output=True, text=True, timeout=180)
        assert p.returncode == 0, p.stderr
        env = os.environ.copy()
        env.update({"SDL_VIDEODRIVER": "dummy", "CPLUS_BROWSER_MAX_FRAMES": "1",
                    "CPLUS_BROWSER_DUMP_FRAME": frame_png})
        p = subprocess.run(
            [BIN, "open", url, "--width", str(width),
             "--height", str(page_height + TOOLBAR_H + STATUS_H)],
            capture_output=True, text=True, env=env, timeout=180)
        assert p.returncode == 0, p.stderr
        assert "window closed after 1 frame" in p.stderr, p.stderr
        assert os.path.isfile(frame_png), p.stderr
        return _read_png(cli_png), _read_png(frame_png)

    return run


def _page_region(frame):
    """Window frame with the chrome stripped: (width, page-height, ch, rows)."""
    w, h, ch, rows = frame
    top = TOOLBAR_H
    bottom = h - STATUS_H
    assert bottom > top
    return w, bottom - top, ch, rows[top:bottom]


def _compare(cli_img, frame_img):
    cw, _ch_h, ch, crows = _page_region(frame_img)
    dw, dh, dch, drows = cli_img
    assert ch == dch
    assert _page_region(frame_img)[0] == dw == WIDTH
    page_h = _page_region(frame_img)[1]
    assert dh >= page_h, (dh, page_h)
    diff = 0
    total = cw * page_h
    for y in range(page_h):
        a = crows[y]
        b = drows[y]
        if a == b:
            continue
        for x in range(cw):
            if a[x * ch:x * ch + 3] != b[x * ch:x * ch + 3]:
                diff += 1
    return diff, total


def _has_color(img, rgb):
    w, h, ch, rows = img
    needle = bytes(rgb)
    for y in range(h):
        row = rows[y]
        start = 0
        while True:
            i = row.find(needle, start)
            if i < 0:
                break
            if i % ch == 0:
                return True
            start = i + 1
    return False


def test_window_matches_cli_on_hacker_news(site, render_pair):
    """Real HN: window page region is pixel-identical to the CLI render."""
    cli_img, frame_img = render_pair(site + "hn.html", "hn")
    # standards mode is actually active: orange header bar and page background
    assert _has_color(frame_img, (255, 102, 0)), "window render lost the HN header"
    assert _has_color(frame_img, (246, 246, 239)), "window render lost the HN page bg"
    assert _has_color(cli_img, (255, 102, 0))
    diff, total = _compare(cli_img, frame_img)
    assert diff == 0, "window page differs from CLI render by %d/%d pixels" % (diff, total)


def test_window_matches_cli_on_example_domain(site, render_pair):
    """Centered 26em column from the viewport meta page renders the same."""
    cli_img, frame_img = render_pair(site + "example.html", "example")
    diff, total = _compare(cli_img, frame_img)
    assert diff == 0, "window page differs from CLI render by %d/%d pixels" % (diff, total)


def test_window_matches_cli_on_table_layout_page(site, render_pair):
    """Colspan/bgcolor table page (presentational attributes) stays in sync."""
    cli_img, frame_img = render_pair(site + "table-layout.html", "table")
    assert _has_color(frame_img, (0, 255, 0))
    assert _has_color(frame_img, (255, 0, 0))
    diff, total = _compare(cli_img, frame_img)
    assert diff == 0, "window page differs from CLI render by %d/%d pixels" % (diff, total)


def test_window_matches_cli_on_legacy_compat_page(render_pair):
    """A page with no standards markers renders identically in vendored mode."""
    hello = os.path.join(PAGES, "hello.html")
    cli_img, frame_img = render_pair(hello, "hello")
    diff, total = _compare(cli_img, frame_img)
    assert diff == 0, "window page differs from CLI render by %d/%d pixels" % (diff, total)


def test_standards_gate_is_shared_by_window_and_cli():
    """The standards detector lives in one module used by both pipelines."""
    style_src = open(os.path.join(APP, "src", "style", "fc_style_ua.cp")).read()
    cli_src = open(os.path.join(APP, "src", "cli", "fc_cli.cp")).read()
    win_src = open(os.path.join(APP, "src", "window", "fc_window.cp")).read()
    assert "fc_style_doc_prefers_standards" in style_src
    assert "fc_style_doc_prefers_standards" in cli_src
    assert "fc_style_doc_prefers_standards" in win_src
    assert "fc_cli_doc_prefers_standards" not in cli_src
    for call in ("fc_style_set_standards", "fc_css_set_debug_fidelity",
                 "fc_layout_set_debug_fidelity", "fc_layout_set_standards"):
        assert call in win_src, call
    # the window must not hard-wire compatibility mode for every page
    assert "fc_css_set_debug_fidelity(1)" not in win_src
    assert "fc_layout_set_debug_fidelity(1)" not in win_src
