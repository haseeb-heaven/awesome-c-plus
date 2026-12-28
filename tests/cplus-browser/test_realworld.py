#!/usr/bin/env python3
"""Real-world layout regression tests for cplus-browser.

Snapshots of real pages (Hacker News, example.com) plus a table-layout page
exercise browser semantics: inline wrapping at the container width, max-width
with auto margins, HTML tables with content-sized columns and colspan, and
presentational attributes (bgcolor, align).

Run: python3 -m pytest tests/cplus-browser/test_realworld.py
"""
import os
import struct
import subprocess
import zlib

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
PAGES = os.path.join(HERE, "fixtures", "realworld")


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


def _pixel(img, x, y):
    w, h, ch, rows = img
    r = rows[y]
    return r[x * ch], r[x * ch + 1], r[x * ch + 2]


def _bbox(img, color):
    w, h, ch, rows = img
    needle = bytes(color)
    xs = []
    ys = []
    for y in range(h):
        row = rows[y]
        start = 0
        while True:
            i = row.find(needle, start)
            if i < 0:
                break
            if i % ch == 0:
                xs.append(i // ch)
                ys.append(y)
            start = i + 1
    if not xs:
        return None
    return (min(xs), min(ys), max(xs), max(ys))


def _ink_bbox(img, x0=0, x1=None, y0=0, y1=None, thresh=200):
    w, h, ch, rows = img
    if x1 is None:
        x1 = w
    if y1 is None:
        y1 = h
    xs = []
    ys = []
    for y in range(y0, y1):
        r = rows[y]
        for x in range(x0, x1):
            if r[x * ch] < thresh or r[x * ch + 1] < thresh or r[x * ch + 2] < thresh:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return (min(xs), min(ys), max(xs), max(ys))


def _ink_rows(img, x0=0, x1=None, y0=0, y1=None):
    w, h, ch, rows = img
    if x1 is None:
        x1 = w
    if y1 is None:
        y1 = h
    out = []
    for y in range(y0, y1):
        r = rows[y]
        if any(r[x * ch] < 200 or r[x * ch + 1] < 200 or r[x * ch + 2] < 200
               for x in range(x0, x1)):
            out.append(y)
    return out


def _bands(ys):
    bands = []
    for y in ys:
        if bands and y == bands[-1][1] + 1:
            bands[-1][1] = y
        else:
            bands.append([y, y])
    return [tuple(b) for b in bands]


@pytest.fixture(scope="module")
def render(tmp_path_factory):
    _ensure_built()
    out_dir = tmp_path_factory.mktemp("realworld")

    def run(page):
        out = os.path.join(out_dir, page[:-5] + ".png")
        p = subprocess.run(
            [BIN, "render", os.path.join(PAGES, page), "--width", "1200", "--height", "800",
             "-o", out], capture_output=True, text=True)
        assert p.returncode == 0, p.stderr
        return _read_png(out)

    return run


def test_example_com_is_centered_and_wrapped(render):
    img = render("example.html")
    box = _ink_bbox(img)
    assert box is not None
    left, top, right, bottom = box
    # body max-width:26em with margin:auto keeps the column narrow and centered
    assert 280 <= left <= 420, box
    assert 780 <= right <= 920, box
    assert right - left <= 520, box
    assert abs((left + right) / 2 - 600) <= 40, box
    bands = _bands(_ink_rows(img, y1=600))
    assert len(bands) >= 3, bands  # paragraph wraps into several lines
    assert bands[0][0] >= 180, bands  # padding-top:25vh pushes it down


def test_hn_orange_header_and_table_columns(render):
    img = render("hn.html")
    orange = _bbox(img, (255, 102, 0))
    assert orange is not None
    # 85% width table centered in the viewport: header bar does not span edge to edge
    assert orange[0] >= 60 and orange[2] <= 1140, orange
    assert orange[2] - orange[0] >= 850, orange
    assert orange[1] <= 20 and orange[3] - orange[1] >= 16, orange
    # page background #f6f6ef under the header
    page = _bbox(img, (246, 246, 239))
    assert page is not None and page[3] > 800, page
    # stories are laid out in a left-aligned title column inside the table
    ink = _ink_bbox(img, y0=orange[3] + 4)
    assert ink is not None
    assert ink[0] <= orange[0] + 60, (ink, orange)
    assert ink[2] <= orange[2], (ink, orange)
    # many distinct story text lines, not one collapsed run
    bands = _bands(_ink_rows(img, x0=130, x1=orange[2]))
    assert len(bands) >= 60, len(bands)
    # rank column sits left of the title column
    rank = _ink_bbox(img, x0=orange[0], x1=130, y0=orange[3] + 4, y1=orange[3] + 60)
    assert rank is not None and rank[0] >= orange[0], rank


def test_table_columns_and_colspan(render):
    img = render("table-layout.html")
    green = _bbox(img, (0, 255, 0))
    blue = _bbox(img, (0, 0, 255))
    red = _bbox(img, (255, 0, 0))
    yellow = _bbox(img, (255, 255, 0))
    magenta = _bbox(img, (255, 0, 255))
    assert green and blue and red and yellow and magenta
    # three columns in one row: green, blue, red side by side
    assert green[0] == 0 and green[2] >= 60, green
    assert blue[0] - green[2] in (1, 2) and red[0] - blue[2] in (1, 2), (green, blue, red)
    assert red[2] == 1199, red
    assert green[1] == blue[1] == red[1], (green, blue, red)
    # colspan=2 cell covers columns one and two, second row
    assert yellow[0] == 0 and abs(yellow[2] - blue[2]) <= 1, (yellow, blue)
    assert yellow[1] > green[3], (yellow, green)
    assert abs(magenta[0] - red[0]) <= 1 and magenta[1] == yellow[1], (magenta, red, yellow)
