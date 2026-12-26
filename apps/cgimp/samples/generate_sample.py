#!/usr/bin/env python3
"""Generates samples/landscape.png (960x600) with a pure-Python PNG writer.

Run from this folder:  python3 generate_sample.py
The image is a stylised sunset lake used by the README, the GUI screenshot and
the tests, so editing the editor's sample never needs any third-party library.
"""
import math
import struct
import zlib
from pathlib import Path

W, H = 960, 600
HORIZON = 392


def lerp(a, b, t):
    return a + (b - a) * t


def clamp(v):
    return 0 if v < 0 else (255 if v > 255 else int(round(v)))


def sky_color(y):
    t = y / float(HORIZON)
    top = (24, 30, 84)
    mid = (196, 86, 110)
    bot = (252, 176, 92)
    if t < 0.62:
        k = t / 0.62
        return tuple(lerp(top[i], mid[i], k) for i in range(3))
    k = (t - 0.62) / 0.38
    return tuple(lerp(mid[i], bot[i], k) for i in range(3))


def ridge(x, base, amp, seed):
    # sum of sines gives a jagged but smooth mountain silhouette
    return base - amp * (
        0.55 * math.sin(x * 0.011 + seed)
        + 0.30 * math.sin(x * 0.023 + seed * 1.7)
        + 0.15 * math.sin(x * 0.051 + seed * 2.3)
    )


def main():
    px = bytearray(W * H * 4)
    sun_x, sun_y, sun_r = 610.0, 300.0, 58.0

    ridge_far = [ridge(x, HORIZON - 52, 44, 1.0) for x in range(W)]
    ridge_near = [ridge(x, HORIZON - 14, 34, 3.4) for x in range(W)]

    for y in range(H):
        for x in range(W):
            r = g = b = 0.0
            if y < HORIZON:
                r, g, b = sky_color(y)
                # glowing sun
                d = math.hypot(x - sun_x, y - sun_y)
                if d < sun_r:
                    r, g, b = 255.0, 236.0, 170.0
                elif d < sun_r + 46:
                    k = 1.0 - (d - sun_r) / 46.0
                    r += 70 * k
                    g += 55 * k
                    b += 18 * k
                # a few faint stars up high
                if y < 130 and ((x * 7919 + y * 104729) % 977 == 0) and math.hypot(x - sun_x, y - sun_y) > 150:
                    r, g, b = 235.0, 238.0, 250.0
                # mountain layers
                if y >= ridge_far[x]:
                    shade = 0.55 + 0.25 * (y - ridge_far[x]) / 60.0
                    r, g, b = 92 * shade, 62 * shade, 118 * shade
                if y >= ridge_near[x]:
                    shade = 0.45 + 0.25 * (y - ridge_near[x]) / 40.0
                    r, g, b = 46 * shade, 36 * shade, 74 * shade
            else:
                # lake: mirrored sky, darker and rippled
                mirror_y = HORIZON - (y - HORIZON)
                if mirror_y < 0:
                    mirror_y = 0
                sr, sg, sb = sky_color(mirror_y)
                ripple = 0.8 + 0.2 * math.sin(y * 0.55 + math.sin(x * 0.035) * 2.0)
                fade = 1.0 - 0.55 * (y - HORIZON) / float(H - HORIZON)
                r = sr * 0.72 * ripple * fade + 12
                g = sg * 0.78 * ripple * fade + 16
                b = sb * 0.86 * ripple * fade + 26
                # sun reflection column
                if abs(x - sun_x) < 30 + (y - HORIZON) * 0.12:
                    band = 0.5 + 0.5 * math.sin(y * 0.8 + x * 0.05)
                    k = max(0.0, 1.0 - abs(x - sun_x) / 100.0) * (0.55 + 0.45 * band) * (1.0 - (y - HORIZON) / 260.0)
                    if k > 0:
                        r = lerp(r, 255.0, k * 0.7)
                        g = lerp(g, 214.0, k * 0.7)
                        b = lerp(b, 140.0, k * 0.7)
                # mirrored mountain silhouettes
                if y - HORIZON < 60 and mirror_y >= ridge_far[x] - (HORIZON - 52):
                    pass
            i = (y * W + x) * 4
            px[i] = clamp(r)
            px[i + 1] = clamp(g)
            px[i + 2] = clamp(b)
            px[i + 3] = 255

    # a small sailboat on the lake for visual interest
    bx, by = 250, 470
    for dy in range(0, 12):
        half = 34 - dy
        for dx in range(-half, half + 1):
            i = ((by + dy) * W + (bx + dx)) * 4
            px[i:i + 4] = bytes((38, 30, 48, 255))
    for dy in range(0, 70):
        half = int(22 * (1.0 - dy / 70.0))
        for dx in range(-half, half + 1):
            i = ((by - dy) * W + (bx + dx)) * 4
            px[i:i + 4] = bytes((244, 232, 208, 255))
    for dy in range(0, 56):
        half = int(16 * (dy / 56.0))
        for dx in range(0, half + 1):
            i = ((by - 4 - dy) * W + (bx - 4 - dx)) * 4
            px[i:i + 4] = bytes((222, 92, 112, 255))

    raw = bytearray()
    for y in range(H):
        raw.append(0)
        raw.extend(px[y * W * 4:(y + 1) * W * 4])

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    out = Path(__file__).resolve().parent / "landscape.png"
    out.write_bytes(png)
    print(f"wrote {out} ({len(png)} bytes)")


if __name__ == "__main__":
    main()
