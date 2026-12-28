#!/usr/bin/env python3
"""Inline <svg> page render tests for cplus-browser.

Regression coverage for the blank `svg.html` render: the inline <svg>
element must be dispatched to the SVG rasterizer, sized from its width /
height attributes (CSS content box), and its shapes serialized from the DOM
must paint at the same size and position as the upstream Falco golden.

Run: python3 -m pytest tests/cplus-browser/test_svg_render.py
"""
import os
import shutil
import struct
import subprocess
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
PAGES = os.path.join(HERE, "fixtures", "pages")
GOLDEN = os.path.join(HERE, "fixtures", "golden")
SVG_PAGE = os.path.join(PAGES, "svg.html")
SVG_GOLDEN = os.path.join(GOLDEN, "svg.png")


def ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def decode_png(path):
    """Decode an 8-bit RGB/RGBA PNG into (width, height, pixel(x, y) -> (r, g, b))."""
    with open(path, "rb") as fh:
        data = fh.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    pos = 8
    width = height = color_type = 0
    idat = bytearray()
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        tag = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            width, height, _depth, color_type, _, _, _ = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat.extend(body)
        elif tag == b"IEND":
            break
    bpp = 4 if color_type == 6 else 3
    raw = zlib.decompress(bytes(idat))
    stride = width * bpp
    prev = bytearray(stride)
    rows = []
    off = 0
    for _y in range(height):
        flt = raw[off]
        off += 1
        line = bytearray(raw[off : off + stride])
        off += stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if flt == 1:
                line[i] = (line[i] + a) & 0xFF
            elif flt == 2:
                line[i] = (line[i] + b) & 0xFF
            elif flt == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 0xFF
            elif flt == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 0xFF
        rows.append(line)
        prev = line

    def pixel(x, y):
        line = rows[y]
        return (line[x * bpp], line[x * bpp + 1], line[x * bpp + 2])

    return width, height, pixel


def nonwhite_stats(pixel, width, height):
    """Return (count, (x0, y0, x1, y1)) for non-white pixels."""
    count = 0
    x0 = y0 = 1 << 30
    x1 = y1 = -1
    for y in range(height):
        for x in range(width):
            if pixel(x, y) != (255, 255, 255):
                count += 1
                if x < x0:
                    x0 = x
                if y < y0:
                    y0 = y
                if x > x1:
                    x1 = x
                if y > y1:
                    y1 = y
    return count, (x0, y0, x1, y1)


def render_page(page, out, *extra):
    ensure_built()
    p = subprocess.run(
        [BIN, "render", page, "--width", "800", "--height", "600", "-o", out, *extra],
        capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    return p


def test_svg_page_paints_all_shapes(tmp_path):
    out = str(tmp_path / "svg.png")
    render_page(SVG_PAGE, out)
    w, h, pixel = decode_png(out)
    assert (w, h) == (800, 600)
    nonwhite, bbox = nonwhite_stats(pixel, w, h)
    # The fixture has five filled/stroked shapes; a blank render is 0 pixels.
    assert nonwhite > 20000, f"svg page painted only {nonwhite} non-white pixels (bbox {bbox})"

    # Each shape's flat interior colour is present in bulk.
    expected = [
        ((9, 105, 218), 5000),   # rect fill #0969da
        ((207, 34, 46), 2000),   # circle fill #cf222e
        ((26, 127, 55), 3000),   # ellipse fill #1a7f37
        ((130, 80, 223), 1500),  # path fill #8250df
        ((212, 167, 44), 300),   # line stroke #d4a72c
    ]
    counts = {}
    for y in range(h):
        for x in range(w):
            c = pixel(x, y)
            counts[c] = counts.get(c, 0) + 1
    for color, minimum in expected:
        assert counts.get(color, 0) >= minimum, (color, counts.get(color, 0), minimum)


def test_svg_page_geometry_matches_golden(tmp_path):
    out = str(tmp_path / "svg.png")
    render_page(SVG_PAGE, out)
    w, h, pixel = decode_png(out)
    gw, gh, gpx = decode_png(SVG_GOLDEN)
    assert (w, h) == (gw, gh) == (800, 600)

    _, bbox = nonwhite_stats(pixel, w, h)
    _, gbbox = nonwhite_stats(gpx, gw, gh)
    for got, want, edge in zip(bbox, gbbox, ("left", "top", "right", "bottom")):
        assert abs(got - want) <= 2, f"{edge} edge {got} differs from golden {want}"

    # Probe the centre of each shape; colours match both the CSS and Falco.
    probes = {
        (96, 66): (9, 105, 218),
        (276, 76): (207, 34, 46),
        (216, 176): (26, 127, 55),
        (96, 166): (130, 80, 223),
        (266, 136): (212, 167, 44),
    }
    for (x, y), color in probes.items():
        assert pixel(x, y) == color, ((x, y), pixel(x, y), color)
        assert gpx(x, y) == color, ((x, y), gpx(x, y), color)
    assert pixel(5, 5) == (255, 255, 255)


def test_svg_width_height_attributes_size_the_box(tmp_path):
    page = tmp_path / "box.html"
    page.write_text(
        "<!DOCTYPE html><html><head><style>body { margin: 0; background: #fff; }"
        " svg { display: block; }</style></head><body>"
        '<svg width="120" height="60" viewBox="0 0 120 60">'
        '<rect x="0" y="0" width="120" height="60" fill="#ff0000"/></svg></body></html>')
    out = str(tmp_path / "box.png")
    render_page(str(page), out)
    w, h, pixel = decode_png(out)
    nonwhite, bbox = nonwhite_stats(pixel, w, h)
    assert bbox == (0, 0, 119, 59), f"svg box bbox {bbox} does not match width/height attrs"
    assert nonwhite == 120 * 60
    assert pixel(0, 0) == (255, 0, 0)
    assert pixel(119, 59) == (255, 0, 0)
    assert pixel(120, 0) == (255, 255, 255)
    assert pixel(0, 60) == (255, 255, 255)
