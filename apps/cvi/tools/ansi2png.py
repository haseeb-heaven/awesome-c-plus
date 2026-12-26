#!/usr/bin/env python3
"""Render cvi's ``--dump-screen`` ANSI stream to a PNG image.

The output is a small HTML page (terminal frame + colored cells) captured with
headless Google Chrome, so screenshots show exactly what the editor drew.

Usage:
    python3 apps/cvi/tools/ansi2png.py screen.ansi out.png [--title "cvi — file"]
"""

from __future__ import annotations

import html
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

FONT_SIZE = 14
LINE_HEIGHT = 19
CELL_W = 8.43
PAD_X = 16
PAD_Y = 12
TITLE_H = 30

# xterm 256-colour palette ---------------------------------------------------

BASE16 = [
    "#1c1f26", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#d7dce2",
    "#5c6370", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#ffffff",
]


def color_hex(idx: int) -> str:
    if idx < 16:
        return BASE16[idx]
    if idx < 232:
        idx -= 16
        r, g, b = idx // 36, (idx // 6) % 6, idx % 6
        conv = [0, 95, 135, 175, 215, 255]
        return "#%02x%02x%02x" % (conv[r], conv[g], conv[b])
    v = 8 + (idx - 232) * 10
    if v > 255:
        v = 255
    return "#%02x%02x%02x" % (v, v, v)


class Cell:
    __slots__ = ("ch", "fg", "bg", "flags")

    def __init__(self):
        self.ch = " "
        self.fg = None
        self.bg = None
        self.flags = set()

    def copy_style(self, other: "Cell") -> None:
        self.fg = other.fg
        self.bg = other.bg
        self.flags = set(other.flags)


def parse_ansi(data: str, rows: int, cols: int):
    grid = [[Cell() for _ in range(cols)] for _ in range(rows)]
    style = Cell()
    row = 0
    col = 0
    i = 0
    n = len(data)
    while i < n:
        c = data[i]
        if c == "\x1b":
            i += 1
            if i < n and data[i] == "[":
                i += 1
                params = ""
                while i < n and not ("@" <= data[i] <= "~"):
                    params += data[i]
                    i += 1
                if i < n:
                    final = data[i]
                    i += 1
                    if final == "H":
                        parts = params.split(";") if params else []
                        r = int(parts[0]) if parts and parts[0] else 1
                        cc = int(parts[1]) if len(parts) > 1 and parts[1] else 1
                        row, col = r - 1, cc - 1
                    elif final == "K":
                        if 0 <= row < rows:
                            for k in range(max(col, 0), cols):
                                cell = grid[row][k]
                                cell.ch = " "
                                cell.copy_style(style)
                    elif final == "m":
                        apply_sgr(style, params)
            else:
                i += 1
            continue
        if c == "\n":
            row += 1
            col = 0
            i += 1
            continue
        if c == "\r":
            col = 0
            i += 1
            continue
        if 0 <= row < rows and 0 <= col < cols:
            cell = grid[row][col]
            cell.ch = c
            cell.copy_style(style)
        col += 1
        i += 1
    return grid


def apply_sgr(style: Cell, params: str) -> None:
    parts = [int(p) if p.isdigit() else 0 for p in params.split(";")] if params else [0]
    k = 0
    while k < len(parts):
        p = parts[k]
        if p == 0:
            style.fg = None
            style.bg = None
            style.flags = set()
        elif p == 1:
            style.flags.add("bold")
        elif p == 3:
            style.flags.add("italic")
        elif p == 4:
            style.flags.add("underline")
        elif p == 7:
            style.flags.add("reverse")
        elif p == 38 and k + 2 < len(parts) and parts[k + 1] == 5:
            style.fg = color_hex(parts[k + 2])
            k += 2
        elif p == 48 and k + 2 < len(parts) and parts[k + 1] == 5:
            style.bg = color_hex(parts[k + 2])
            k += 2
        k += 1


def cell_css(cell: Cell) -> str:
    css = []
    fg = cell.fg
    bg = cell.bg
    if "reverse" in cell.flags:
        fg, bg = (bg or "#d7dce2"), (fg or "#101318")
    css.append("color:" + (fg or "#d7dce2"))
    if bg:
        css.append("background:" + bg)
    if "bold" in cell.flags:
        css.append("font-weight:700")
    if "italic" in cell.flags:
        css.append("font-style:italic")
    if "underline" in cell.flags:
        css.append("text-decoration:underline")
    return ";".join(css)


def build_html(grid, title: str, cols: int, rows: int) -> str:
    lines = []
    for r in range(rows):
        spans = []
        run = []
        run_style = None
        for c in range(cols):
            cell = grid[r][c]
            css = cell_css(cell)
            ch = html.escape(cell.ch).replace(" ", "&nbsp;") if cell.ch == " " else html.escape(cell.ch)
            if run_style is None:
                run_style = css
            if css != run_style:
                spans.append(f'<span style="{run_style}">{"".join(run)}</span>')
                run = []
                run_style = css
            run.append(ch)
        if run:
            spans.append(f'<span style="{run_style}">{"".join(run)}</span>')
        lines.append("".join(spans))
    body = "\n".join(lines)
    return f"""<!doctype html>
<html><head><meta charset="utf-8"><title>{html.escape(title)}</title>
<style>
  html, body {{ margin: 0; padding: 0; background: #0a0c10; }}
  .frame {{ margin: 18px; width: {cols * CELL_W + 2 * PAD_X:.0f}px; border-radius: 10px; overflow: hidden;
            box-shadow: 0 12px 40px rgba(0,0,0,.55); border: 1px solid #2a303c; background: #101318; }}
  .bar {{ height: {TITLE_H}px; background: #1a1f29; display: flex; align-items: center; padding: 0 12px;
          font: 600 12px -apple-system, "SF Pro Text", "Helvetica Neue", sans-serif; color: #9aa4b2; }}
  .dot {{ width: 10px; height: 10px; border-radius: 50%; display: inline-block; margin-right: 6px; }}
  .title {{ margin-left: 10px; }}
  pre {{ margin: 0; padding: {PAD_Y}px {PAD_X}px; font: {FONT_SIZE}px/{LINE_HEIGHT}px "Menlo", "SF Mono", "DejaVu Sans Mono", monospace;
         color: #d7dce2; white-space: pre; letter-spacing: 0; }}
</style></head>
<body>
<div class="frame">
  <div class="bar"><span class="dot" style="background:#ff5f56"></span><span class="dot" style="background:#ffbd2e"></span><span class="dot" style="background:#27c93f"></span><span class="title">{html.escape(title)}</span></div>
  <pre>{body}</pre>
</div>
</body></html>
"""


def find_chrome() -> str | None:
    candidates = [
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
        "/Applications/Chromium.app/Contents/MacOS/Chromium",
        shutil.which("google-chrome"),
        shutil.which("chromium"),
        shutil.which("chromium-browser"),
    ]
    for c in candidates:
        if c and Path(c).exists():
            return c
    return None


def main() -> int:
    args = sys.argv[1:]
    if len(args) < 2:
        print(__doc__.strip())
        return 2
    src = Path(args[0])
    dst = Path(args[1]).resolve()
    title = "cvi"
    cols = 0
    rows = 0
    i = 2
    while i < len(args):
        if args[i] == "--title" and i + 1 < len(args):
            title = args[i + 1]
            i += 2
        elif args[i] == "--cols" and i + 1 < len(args):
            cols = int(args[i + 1])
            i += 2
        elif args[i] == "--rows" and i + 1 < len(args):
            rows = int(args[i + 1])
            i += 2
        else:
            i += 1
    data = src.read_text(encoding="utf-8", errors="replace")
    # Detect grid size from the cursor-position escapes when not given.
    if not cols or not rows:
        max_r, max_c = 1, 1
        j = 0
        while j < len(data):
            if data[j] == "\x1b" and j + 1 < len(data) and data[j + 1] == "[":
                k = j + 2
                nums = ""
                while k < len(data) and not ("@" <= data[k] <= "~"):
                    nums += data[k]
                    k += 1
                if k < len(data) and data[k] == "H" and nums:
                    parts = nums.split(";")
                    if len(parts) >= 2 and parts[0].isdigit() and parts[1].isdigit():
                        max_r = max(max_r, int(parts[0]))
                        max_c = max(max_c, int(parts[1]))
                j = k + 1
            else:
                j += 1
        cols = cols or max_c
        rows = rows or max_r
    grid = parse_ansi(data, rows, cols)
    page = build_html(grid, title, cols, rows)
    chrome = find_chrome()
    if not chrome:
        print("error: headless Chrome/Chromium not found", file=sys.stderr)
        return 1
    frame_w = int(cols * CELL_W + 2 * PAD_X + 38)
    frame_h = int(TITLE_H + rows * LINE_HEIGHT + 2 * PAD_Y + 38)
    with tempfile.TemporaryDirectory() as td:
        page_path = Path(td) / "screen.html"
        page_path.write_text(page, encoding="utf-8")
        cmd = [
            chrome,
            "--headless=new",
            "--disable-gpu",
            "--hide-scrollbars",
            "--force-device-scale-factor=2",
            f"--window-size={frame_w},{frame_h}",
            f"--user-data-dir={Path(td) / 'chrome-profile'}",
            f"--screenshot={dst}",
            page_path.as_uri(),
        ]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    if not dst.exists() or dst.stat().st_size == 0:
        print("error: Chrome did not produce a screenshot", file=sys.stderr)
        print(proc.stderr[-800:], file=sys.stderr)
        return 1
    print(f"wrote {dst} ({dst.stat().st_size} bytes, {cols}x{rows} cells)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
