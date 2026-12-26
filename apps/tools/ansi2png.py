#!/usr/bin/env python3
"""Render ANSI terminal output to a PNG via headless Chrome.

Used by apps/tools/shots-cgdb.sh for the cgdb TUI screenshots.
"""
import argparse
import html
import os
import re
import subprocess
import sys
import tempfile

CHROME_CANDIDATES = [
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    "/Applications/Chromium.app/Contents/MacOS/Chromium",
]

SGR_COLORS = {
    30: "#1b1e24", 31: "#bf616a", 32: "#a3be8c", 33: "#ebcb8b", 34: "#81a1c1",
    35: "#b48ead", 36: "#88c0d0", 37: "#e5e9f0",
    90: "#6b7280", 91: "#ff6b7a", 92: "#9fe08f", 93: "#ffe08a", 94: "#8fb8ff",
    95: "#d59bf0", 96: "#7fe3e8", 97: "#ffffff",
}
SGR_BG = {
    40: "#2e3440", 41: "#8b3a44", 42: "#5a7a4a", 43: "#8a7a3a", 44: "#3b5a99",
    45: "#7a4f86", 46: "#3a7a80", 47: "#c8ccd4",
    100: "#505a6a", 101: "#d06070", 102: "#7fbf6f", 103: "#d9c46a", 104: "#6a8fe0",
    105: "#b07ad0", 106: "#6fc8cf", 107: "#ffffff",
}

CSS = """
* { box-sizing: border-box; }
body { margin: 0; background: #14161a; display: flex; align-items: center; justify-content: center; min-height: 100vh; font-family: -apple-system, sans-serif; }
.window { border-radius: 10px; overflow: hidden; box-shadow: 0 18px 50px rgba(0,0,0,.6); border: 1px solid #2b2f36; }
.bar { height: 30px; background: #23262c; display: flex; align-items: center; padding: 0 12px; gap: 7px; }
.dot { width: 11px; height: 11px; border-radius: 50%; }
.red { background: #ff5f57; } .yel { background: #febc2e; } .grn { background: #28c840; }
.title { color: #9aa3b2; font-size: 12px; margin-left: 10px; font-family: ui-monospace, Menlo, monospace; }
pre { margin: 0; padding: 14px 16px; background: #1b1e24; color: #d8dee9; font-family: Menlo, "SF Mono", ui-monospace, monospace; font-size: __SIZE__px; line-height: 1.28; white-space: pre; }
"""


def page(title, body, size):
    css = CSS.replace("__SIZE__", str(size))
    return (
        '<!doctype html><html><head><meta charset="utf-8"><style>' + css + '</style></head>'
        '<body><div class="window"><div class="bar"><span class="dot red"></span>'
        '<span class="dot yel"></span><span class="dot grn"></span>'
        '<span class="title">' + html.escape(title) + '</span></div>' + body + '</div></body></html>'
    )


def ansi_to_html(text):
    r = c = 0
    fg = bg = None
    bold = False
    grid = {}
    i = 0
    while i < len(text):
        ch = text[i]
        if ch == "\x1b":
            m = re.match(r"\x1b\[([0-9;?]*)([A-Za-z])", text[i:])
            if not m:
                i += 1
                continue
            params, final = m.group(1), m.group(2)
            i += m.end()
            if final == "H":
                parts = params.split(";") if params else ["1", "1"]
                r = int(parts[0] or 1) - 1
                c = int(parts[1] or 1) - 1 if len(parts) > 1 else 0
            elif final == "J":
                grid.clear()
            elif final == "m":
                nums = [int(x) if x else 0 for x in params.split(";")] if params else [0]
                for n in nums:
                    if n == 0:
                        fg, bg, bold = None, None, False
                    elif n == 1:
                        bold = True
                    elif 30 <= n <= 37 or 90 <= n <= 97:
                        fg = SGR_COLORS.get(n)
                    elif 40 <= n <= 47 or 100 <= n <= 107:
                        bg = SGR_BG.get(n)
            continue
        if ch == "\n":
            r += 1
            c = 0
            i += 1
            continue
        if ch == "\r":
            c = 0
            i += 1
            continue
        grid[(r, c)] = (ch, fg, bg, bold)
        c += 1
        i += 1
    if not grid:
        return "<pre>" + html.escape(text) + "</pre>"
    maxr = max(k[0] for k in grid) + 1
    maxc = max(k[1] for k in grid) + 1
    out = []
    for rr in range(maxr):
        line = []
        cur = None
        for cc in range(maxc):
            cell = grid.get((rr, cc))
            if cell is None:
                if cur is not None:
                    line.append("</span>")
                    cur = None
                line.append(" ")
                continue
            ch, f, b, bd = cell
            style = (f, b, bd)
            if style != cur:
                if cur is not None:
                    line.append("</span>")
                css = []
                if f:
                    css.append("color:" + f)
                if b:
                    css.append("background:" + b)
                if bd:
                    css.append("font-weight:700")
                line.append('<span style="' + ";".join(css) + '">' if css else "<span>")
                cur = style
            line.append(html.escape(ch))
        if cur is not None:
            line.append("</span>")
        out.append("".join(line).rstrip())
    return "<pre>" + "\n".join(out) + "</pre>"


def find_chrome():
    for path in CHROME_CANDIDATES:
        if os.path.exists(path):
            return path
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--ansi", required=True, help="file with ANSI output")
    ap.add_argument("--title", default="terminal")
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", type=int, default=12)
    ap.add_argument("--cols", type=int, default=100)
    ap.add_argument("--rows", type=int, default=28)
    args = ap.parse_args()
    chrome = find_chrome()
    if chrome is None:
        print("ansi2png: no Chrome/Chromium found for headless rendering", file=sys.stderr)
        return 1
    with open(args.ansi, encoding="utf-8") as fh:
        data = fh.read()
    body = ansi_to_html(data)
    width = int(args.cols * args.size * 0.62 + 70)
    height = int(args.rows * args.size * 1.28 + 30 + 28 + 24)
    with tempfile.TemporaryDirectory() as td:
        hp = os.path.join(td, "page.html")
        with open(hp, "w", encoding="utf-8") as fh:
            fh.write(page(args.title, body, args.size))
        subprocess.run(
            [chrome, "--headless=new", "--disable-gpu", "--hide-scrollbars",
             "--window-size=%d,%d" % (width, height), "--force-device-scale-factor=2",
             "--screenshot=" + args.out, "file://" + hp],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print("wrote", args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
