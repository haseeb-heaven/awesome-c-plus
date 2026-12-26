#!/usr/bin/env python3
"""Render catatui ANSI frames to PNG "terminal window" screenshots.

Usage:
    PYTHONPATH=~/.capy/work/pylibs python3 apps/catatui/tools/render_png.py \
        --out docs/screenshots/catatui

Runs `catatui render-frame --ansi --demo NAME` for every demo, parses the
escape stream into a cell grid (cursor positioning + SGR colours, 16/256/RGB)
and draws the grid with Menlo into a screenshot with a window title bar.
"""
import argparse
import os
import subprocess
import sys
import unicodedata

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:  # pragma: no cover
    sys.stderr.write("error: Pillow is required (pip install pillow)\n")
    sys.exit(1)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PROJ = os.path.join(ROOT, "apps", "catatui")
BIN = os.path.join(PROJ, "bin", "catatui")

DEMOS = [
    ("dashboard", 100, 30, 42),
    ("gallery", 100, 30, 2),
    ("colours", 100, 30, 4),
    ("layout", 100, 30, 0),
    ("barchart", 100, 30, 3),
    ("sparkline", 100, 30, 12),
    ("table", 100, 30, 4),
    ("list", 100, 30, 5),
    ("tabs", 100, 30, 3),
    ("gauge", 100, 30, 12),
    ("calendar", 100, 30, 0),
    ("canvas", 100, 30, 9),
    ("chart", 100, 30, 7),
    ("inline", 100, 30, 8),
]

TITLES = {
    "dashboard": "catatui demo — live dashboard",
    "gallery": "catatui demo — widget gallery",
    "colours": "catatui demo — colours & styles",
    "layout": "catatui demo — layout constraints",
    "barchart": "catatui demo — bar chart",
    "sparkline": "catatui demo — sparkline",
    "table": "catatui demo — table",
    "list": "catatui demo — list",
    "tabs": "catatui demo — tabs",
    "gauge": "catatui demo — gauge & line gauge",
    "calendar": "catatui demo — calendar",
    "canvas": "catatui demo — canvas / braille",
    "chart": "catatui demo — chart",
    "inline": "catatui demo — inline viewport",
}

# Tokyo Night-like palette matching the terminal screenshots.
PALETTE16 = [
    (21, 22, 30), (247, 118, 142), (158, 206, 106), (224, 175, 104),
    (122, 162, 247), (187, 154, 247), (125, 207, 255), (169, 177, 214),
    (65, 72, 104), (247, 118, 142), (158, 206, 106), (224, 175, 104),
    (122, 162, 247), (187, 154, 247), (125, 207, 255), (192, 202, 245),
]
DEF_FG = (192, 202, 245)
DEF_BG = (26, 27, 38)

CUBE = [0, 95, 135, 175, 215, 255]


def color256(idx):
    if idx < 16:
        return PALETTE16[idx]
    if idx < 232:
        n = idx - 16
        return (CUBE[n // 36], CUBE[(n // 6) % 6], CUBE[n % 6])
    g = 8 + (idx - 232) * 10
    return (g, g, g)


class Style:
    __slots__ = ("fg", "bg", "attrs")

    def __init__(self):
        self.fg = None
        self.bg = None
        self.attrs = frozenset()

    def copy(self):
        s = Style()
        s.fg = self.fg
        s.bg = self.bg
        s.attrs = self.attrs
        return s


def apply_sgr(style, params):
    if not params:
        params = [0]
    nums = []
    for tok in params.split(";"):
        nums.append(int(tok) if tok else 0)
    i = 0
    while i < len(nums):
        n = nums[i]
        if n == 0:
            style.fg = None
            style.bg = None
            style.attrs = frozenset()
        elif n in (1, 2, 3, 4, 5, 6, 7, 8, 9):
            style.attrs = style.attrs | {n}
        elif n == 22:
            style.attrs = style.attrs - {1, 2}
        elif n == 23:
            style.attrs = style.attrs - {3}
        elif n == 24:
            style.attrs = style.attrs - {4}
        elif n == 27:
            style.attrs = style.attrs - {7}
        elif n == 39:
            style.fg = None
        elif n == 49:
            style.bg = None
        elif 30 <= n <= 37:
            style.fg = PALETTE16[n - 30]
        elif 90 <= n <= 97:
            style.fg = PALETTE16[8 + n - 90]
        elif 40 <= n <= 47:
            style.bg = PALETTE16[n - 40]
        elif 100 <= n <= 107:
            style.bg = PALETTE16[8 + n - 100]
        elif n in (38, 48):
            target = "fg" if n == 38 else "bg"
            if i + 1 < len(nums):
                mode = nums[i + 1]
                if mode == 5 and i + 2 < len(nums):
                    setattr(style, target, color256(nums[i + 2]))
                    i += 2
                elif mode == 2 and i + 4 < len(nums):
                    setattr(style, target, (nums[i + 2], nums[i + 3], nums[i + 4]))
                    i += 4
        i += 1


def parse_ansi(data):
    grid = {}
    r = 0
    c = 0
    style = Style()
    i = 0
    n = len(data)
    while i < n:
        ch = data[i]
        if ch == "\x1b":
            if i + 1 < n and data[i + 1] == "[":
                j = i + 2
                while j < n and not ("@" <= data[j] <= "~"):
                    j += 1
                if j >= n:
                    break
                final = data[j]
                params = data[i + 2:j]
                if final == "H":
                    parts = params.split(";") if params else []
                    row = int(parts[0]) if parts and parts[0] else 1
                    col = int(parts[1]) if len(parts) > 1 and parts[1] else 1
                    r, c = row - 1, col - 1
                elif final == "J":
                    if params in ("2", ""):
                        grid = {}
                    r, c = 0, 0
                elif final == "m":
                    apply_sgr(style, params)
                i = j + 1
                continue
            i += 2
            continue
        if ch == "\n":
            r += 1
            c = 0
        elif ch == "\r":
            c = 0
        else:
            w = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
            grid[(r, c)] = (ch, style.copy(), w)
            if w == 2:
                grid[(r, c + 1)] = (None, style.copy(), 0)
            c += w
        i += 1
    return grid


def load_font(path, size, index=0, fallback=None):
    for p, idx in ((path, index), (fallback, 0)):
        if p and os.path.exists(p):
            try:
                return ImageFont.truetype(p, size, index=idx)
            except Exception:
                try:
                    return ImageFont.truetype(p, size)
                except Exception:
                    continue
    return ImageFont.load_default()


def render(data, cols, rows, title, out_path, font_size=18):
    grid = parse_ansi(data)
    mono = "/System/Library/Fonts/Menlo.ttc"
    font = load_font(mono, font_size, 0)
    bold = load_font(mono, font_size, 1, mono)
    font_small = load_font(mono, 14, 0)
    title_font = load_font("/System/Library/Fonts/SFNS.ttf", 15, 0, mono)
    braille_font = load_font("/System/Library/Fonts/Apple Braille.ttf", font_size, 0, "/System/Library/Fonts/Apple Symbols.ttf")

    cw = max(8, int(round(font.getlength("M"))))
    ch = int(round(font_size * 1.28))
    ascent, descent = font.getmetrics()
    y_off = (ch - (ascent + descent)) // 2

    pad = 22
    bar_h = 36
    margin = 36
    text_w = cols * cw
    text_h = rows * ch
    win_w = text_w + pad * 2
    win_h = text_h + pad * 2 + bar_h
    img = Image.new("RGB", (win_w + margin * 2, win_h + margin * 2), (11, 13, 20))
    d = ImageDraw.Draw(img)

    wx, wy = margin, margin
    d.rounded_rectangle([wx, wy, wx + win_w, wy + win_h], radius=14, fill=DEF_BG, outline=(44, 49, 68), width=1)
    d.rounded_rectangle([wx, wy, wx + win_w, wy + bar_h + 12], radius=14, fill=(33, 35, 50))
    d.rectangle([wx + 1, wy + bar_h - 4, wx + win_w - 1, wy + bar_h + 12], fill=(33, 35, 50))
    d.line([wx, wy + bar_h + 12, wx + win_w, wy + bar_h + 12], fill=(44, 49, 68))
    for k, col in enumerate([(255, 95, 86), (255, 189, 46), (39, 201, 63)]):
        cx = wx + 20 + k * 20
        cy = wy + bar_h // 2
        d.ellipse([cx - 6, cy - 6, cx + 6, cy + 6], fill=col)
    tw = title_font.getlength(title)
    d.text((wx + (win_w - tw) / 2, wy + bar_h // 2 - 9), title, font=title_font, fill=(160, 170, 200))

    ox = wx + pad
    oy = wy + bar_h + 12 + pad
    for r in range(rows):
        for c in range(cols):
            cell = grid.get((r, c))
            style = cell[1] if cell else Style()
            fg = style.fg if style.fg is not None else DEF_FG
            bg = style.bg if style.bg is not None else DEF_BG
            if 7 in style.attrs:
                fg, bg = bg, fg
            x0 = ox + c * cw
            y0 = oy + r * ch
            if bg != DEF_BG:
                d.rectangle([x0, y0, x0 + cw - 1, y0 + ch - 1], fill=bg)
            if cell is None or cell[0] is None or cell[0] == " ":
                continue
            glyph = cell[0]
            cp = ord(glyph)
            if 0x2800 <= cp <= 0x28FF:
                use_font = braille_font
            elif 1 in style.attrs and cp < 0x80:
                use_font = bold
            else:
                use_font = font
            if 8 in style.attrs:
                continue  # hidden
            draw_fg = fg
            if use_font is braille_font:
                gw = braille_font.getlength(glyph)
                d.text((x0 + (cw - gw) / 2, y0 + y_off), glyph, font=use_font, fill=draw_fg)
            else:
                d.text((x0, y0 + y_off), glyph, font=use_font, fill=draw_fg)
            if 4 in style.attrs:
                d.line([x0, y0 + ch - 3, x0 + cw, y0 + ch - 3], fill=draw_fg)
            if 9 in style.attrs:
                d.line([x0, y0 + ch // 2, x0 + cw, y0 + ch // 2], fill=draw_fg)
    d.text((margin, win_h + margin + 10), "catatui · Modern C+ · " + title.split("—")[-1].strip(),
           font=font_small, fill=(90, 98, 125))
    img.save(out_path, "PNG")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "docs", "screenshots", "catatui"))
    ap.add_argument("--demo", action="append", default=[])
    ap.add_argument("--width", type=int, default=0)
    ap.add_argument("--height", type=int, default=0)
    ap.add_argument("--font-size", type=int, default=18)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    demos = [d for d in DEMOS if not args.demo or d[0] in args.demo]
    for name, w, h, frame in demos:
        w = args.width or w
        h = args.height or h
        p = subprocess.run([BIN, "render-frame", "--ansi", "--demo", name, "--frame", str(frame),
                            "--width", str(w), "--height", str(h)],
                           capture_output=True, timeout=60)
        if p.returncode != 0:
            sys.stderr.write(f"{name}: render failed: {p.stderr.decode('utf-8', 'replace')}\n")
            return 1
        data = p.stdout.decode("utf-8", "replace")
        title = TITLES.get(name, f"catatui demo — {name}")
        out = os.path.join(args.out, name + ".png")
        render(data, w, h, title, out, args.font_size)
        print(f"wrote {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
