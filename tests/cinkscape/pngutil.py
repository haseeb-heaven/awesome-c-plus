"""Minimal dependency-free PNG reader used by the cinkscape test-suite.

Supports 8-bit RGB / RGBA non-interlaced PNGs with all five PNG row filters,
which covers both cinkscape's own output (filter 0) and librsvg's
rsvg-convert output (filter 1..4) used as the reference rasteriser.
"""

import struct
import zlib

PNG_SIG = b"\x89PNG\r\n\x1a\n"


def _paeth(a, b, c):
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def read_png(path):
    data = open(path, "rb").read()
    if data[:8] != PNG_SIG:
        raise ValueError(f"{path}: not a PNG")
    pos = 8
    idat = b""
    w = h = bitdepth = colortype = None
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        ctype = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            w, h, bitdepth, colortype, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
            if bitdepth != 8 or interlace != 0 or colortype not in (2, 6):
                raise ValueError("unsupported PNG format")
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
    bpp = 4 if colortype == 6 else 3
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows = []
    prev = bytearray(stride)
    pos = 0
    for _ in range(h):
        ft = raw[pos]
        cur = bytearray(raw[pos + 1:pos + 1 + stride])
        pos += 1 + stride
        if ft == 1:
            for i in range(bpp, stride):
                cur[i] = (cur[i] + cur[i - bpp]) & 0xFF
        elif ft == 2:
            for i in range(stride):
                cur[i] = (cur[i] + prev[i]) & 0xFF
        elif ft == 3:
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                cur[i] = (cur[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ft == 4:
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                up = prev[i]
                upleft = prev[i - bpp] if i >= bpp else 0
                cur[i] = (cur[i] + _paeth(left, up, upleft)) & 0xFF
        elif ft != 0:
            raise ValueError(f"bad PNG filter {ft}")
        rows.append(bytes(cur))
        prev = cur
    return w, h, bpp, rows


def pixel(png, x, y):
    w, h, bpp, rows = png
    off = x * bpp
    px = rows[y][off:off + bpp]
    if bpp == 3:
        return px[0], px[1], px[2], 255
    return px[0], px[1], px[2], px[3]


def mean_abs_diff(png_a, png_b, step=2):
    """Mean absolute RGB difference per channel between two same-sized PNGs
    (alpha composited over white). Returns (mean, fraction_over_40)."""
    wa, ha = png_a[0], png_a[1]
    wb, hb = png_b[0], png_b[1]
    if (wa, ha) != (wb, hb):
        raise ValueError(f"size mismatch {wa}x{ha} vs {wb}x{hb}")

    def comp(p, bg=255):
        r, g, b, a = p
        a /= 255.0
        return (r * a + bg * (1 - a), g * a + bg * (1 - a), b * a + bg * (1 - a))

    total = 0.0
    n = 0
    big = 0
    for y in range(0, ha, step):
        for x in range(0, wa, step):
            ca = comp(pixel(png_a, x, y))
            cb = comp(pixel(png_b, x, y))
            d = (abs(ca[0] - cb[0]) + abs(ca[1] - cb[1]) + abs(ca[2] - cb[2])) / 3.0
            total += d
            n += 1
            if d > 40:
                big += 1
    return total / n, big / n
