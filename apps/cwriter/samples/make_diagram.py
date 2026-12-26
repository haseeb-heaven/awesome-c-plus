#!/usr/bin/env python3
"""Generates samples/diagram.png: the cwriter format pipeline diagram (no PIL)."""
import struct
import zlib
from pathlib import Path

W, H = 920, 340
BG = (255, 255, 255)
INK = (31, 35, 40)
BLUE = (45, 92, 168)
LIGHT = (235, 241, 250)
BORDER = (158, 172, 194)
ARROW = (120, 132, 150)

FONT = {
    "A": ["01110", "10001", "10001", "11111", "10001", "10001", "10001"],
    "B": ["11110", "10001", "10001", "11110", "10001", "10001", "11110"],
    "C": ["01110", "10001", "10000", "10000", "10000", "10001", "01110"],
    "D": ["11110", "10001", "10001", "10001", "10001", "10001", "11110"],
    "E": ["11111", "10000", "10000", "11110", "10000", "10000", "11111"],
    "F": ["11111", "10000", "10000", "11110", "10000", "10000", "10000"],
    "G": ["01110", "10001", "10000", "10111", "10001", "10001", "01110"],
    "H": ["10001", "10001", "10001", "11111", "10001", "10001", "10001"],
    "I": ["01110", "00100", "00100", "00100", "00100", "00100", "01110"],
    "J": ["00111", "00010", "00010", "00010", "00010", "10010", "01100"],
    "K": ["10001", "10010", "10100", "11000", "10100", "10010", "10001"],
    "L": ["10000", "10000", "10000", "10000", "10000", "10000", "11111"],
    "M": ["10001", "11011", "10101", "10101", "10001", "10001", "10001"],
    "N": ["10001", "11001", "10101", "10011", "10001", "10001", "10001"],
    "O": ["01110", "10001", "10001", "10001", "10001", "10001", "01110"],
    "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
    "Q": ["01110", "10001", "10001", "10001", "10101", "10010", "01101"],
    "R": ["11110", "10001", "10001", "11110", "10100", "10010", "10001"],
    "S": ["01111", "10000", "10000", "01110", "00001", "00001", "11110"],
    "T": ["11111", "00100", "00100", "00100", "00100", "00100", "00100"],
    "U": ["10001", "10001", "10001", "10001", "10001", "10001", "01110"],
    "V": ["10001", "10001", "10001", "10001", "10001", "01010", "00100"],
    "W": ["10001", "10001", "10001", "10101", "10101", "10101", "01010"],
    "X": ["10001", "10001", "01010", "00100", "01010", "10001", "10001"],
    "Y": ["10001", "10001", "01010", "00100", "00100", "00100", "00100"],
    "Z": ["11111", "00001", "00010", "00100", "01000", "10000", "11111"],
    "0": ["01110", "10001", "10011", "10101", "11001", "10001", "01110"],
    "1": ["00100", "01100", "00100", "00100", "00100", "00100", "01110"],
    "2": ["01110", "10001", "00001", "00010", "00100", "01000", "11111"],
    "3": ["11110", "00001", "00001", "01110", "00001", "00001", "11110"],
    "+": ["00000", "00100", "00100", "11111", "00100", "00100", "00000"],
    "-": ["00000", "00000", "00000", "11111", "00000", "00000", "00000"],
    " ": ["00000"] * 7,
    ".": ["00000", "00000", "00000", "00000", "00000", "00110", "00110"],
}


class Canvas:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = bytearray(bytes(BG) * (w * h))

    def set(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h:
            i = (y * self.w + x) * 3
            self.px[i:i + 3] = bytes(c)

    def rect(self, x, y, w, h, c):
        for yy in range(max(0, y), min(self.h, y + h)):
            row = bytes(c) * w
            i = (yy * self.w + max(0, x)) * 3
            self.px[i:i + len(row)] = row

    def frame(self, x, y, w, h, c, t=2):
        self.rect(x, y, w, t, c)
        self.rect(x, y + h - t, w, t, c)
        self.rect(x, y, t, h, c)
        self.rect(x + w - t, y, t, h, c)

    def line(self, x0, y0, x1, y1, c, t=2):
        steps = max(abs(x1 - x0), abs(y1 - y0), 1)
        for i in range(steps + 1):
            x = x0 + (x1 - x0) * i // steps
            y = y0 + (y1 - y0) * i // steps
            self.rect(x - t // 2, y - t // 2, t, t, c)

    def arrow(self, x0, y0, x1, y1, c=ARROW):
        self.line(x0, y0, x1, y1, c, 2)
        if x1 > x0:
            self.line(x1 - 8, y1 - 5, x1, y1, c, 2)
            self.line(x1 - 8, y1 + 5, x1, y1, c, 2)
        else:
            self.line(x1 + 8, y1 - 5, x1, y1, c, 2)
            self.line(x1 + 8, y1 + 5, x1, y1, c, 2)

    def text(self, x, y, s, c=INK, scale=2):
        for ch in s.upper():
            g = FONT.get(ch, FONT[" "])
            for r, row in enumerate(g):
                for col, bit in enumerate(row):
                    if bit == "1":
                        self.rect(x + col * scale, y + r * scale, scale, scale, c)
            x += 6 * scale

    def png(self, path):
        raw = bytearray()
        stride = self.w * 3
        for y in range(self.h):
            raw.append(0)
            raw.extend(self.px[y * stride:(y + 1) * stride])

        def chunk(tag, data):
            return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

        ihdr = struct.pack(">IIBBBBB", self.w, self.h, 8, 2, 0, 0, 0)
        out = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
        Path(path).write_bytes(out)


def main():
    c = Canvas(W, H)
    c.rect(0, 0, W, 54, BLUE)
    c.text(24, 16, "CWRITER FORMAT PIPELINE", (255, 255, 255), 3)

    # left: source formats
    boxes_left = [("MARKDOWN", 92), ("HTML", 180)]
    for label, y in boxes_left:
        c.rect(28, y, 210, 56, LIGHT)
        c.frame(28, y, 210, 56, BORDER, 2)
        c.text(44, y + 20, label, BLUE, 2)
        c.arrow(238, y + 28, 318, 200)

    # center: document model
    c.rect(320, 148, 250, 104, BLUE)
    c.text(346, 174, "CWRITER", (255, 255, 255), 3)
    c.text(346, 210, "DOC MODEL", (214, 226, 245), 2)
    c.text(320, 268, "BLOCKS + STYLES + PAGES", (95, 104, 118), 2)

    # right: export targets
    boxes_right = [("MARKDOWN", 40), ("HTML", 128), ("RTF", 216), ("CWD", 304)]
    for label, y in boxes_right:
        c.rect(690, y, 200, 44, LIGHT)
        c.frame(690, y, 200, 44, BORDER, 2)
        c.text(706, y + 15, label, BLUE, 2)
        c.arrow(572, 196, 686, y + 22)

    # page preview glyph bottom-left
    c.rect(60, 262, 96, 56, (255, 255, 255))
    c.frame(60, 262, 96, 56, ARROW, 2)
    for k, ln in enumerate([52, 68, 44, 60]):
        c.rect(72, 274 + k * 10, ln, 3, (170, 178, 190))
    c.text(60, 322, "PAGES", (95, 104, 118), 1)

    c.png(Path(__file__).with_name("diagram.png"))


if __name__ == "__main__":
    main()
