#!/usr/bin/env python3
"""Capture real cwireshark TUI / CLI output and render it to PNG screenshots.

The TUI is driven through a pseudo-terminal; the captured ANSI stream is
replayed onto an in-memory character grid (cursor addressing, erase, SGR
colours) and the final frame is rendered to HTML, then rasterised with
headless Chrome.

Usage: python3 tests/cwireshark/screenshot_tui.py [outdir]
"""
from __future__ import annotations

import fcntl
import html
import os
import pty
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import termios
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
BIN = os.path.join(ROOT, "apps", "cwireshark", "bin", "cwireshark")
OUT = os.path.join(ROOT, "docs", "screenshots", "cwireshark")
sys.path.insert(0, HERE)
import pcapgen  # noqa: E402

CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"

PALETTE = {
    30: "#5c6370", 31: "#e06c75", 32: "#98c379", 33: "#e5c07b", 34: "#61afef",
    35: "#c678dd", 36: "#56b6c2", 37: "#d7dae0",
    90: "#7f848e", 91: "#ff6b81", 92: "#b3e18c", 93: "#ffd580", 94: "#82aaff",
    95: "#d99cff", 96: "#7fe3ee", 97: "#ffffff",
}
DEFAULT_FG = "#cfd6e4"
DEFAULT_BG = "#0f1420"


class Screen:
    def __init__(self, rows, cols):
        self.rows = rows
        self.cols = cols
        self.grid = [[[" ", None, None, False, False, False] for _ in range(cols)] for _ in range(rows)]
        self.r = 0
        self.c = 0
        self.bold = False
        self.dim = False
        self.reverse = False
        self.fg = None
        self.bg = None

    def clear(self):
        for row in self.grid:
            for cell in row:
                cell[0] = " "
                cell[1] = None
                cell[2] = None
                cell[3] = False
                cell[4] = False
                cell[5] = False

    def sgr(self, params):
        if not params:
            params = [0]
        for p in params:
            if p == 0:
                self.bold = self.dim = self.reverse = False
                self.fg = None
                self.bg = None
            elif p == 1:
                self.bold = True
            elif p == 2:
                self.dim = True
            elif p == 7:
                self.reverse = True
            elif p == 22:
                self.bold = self.dim = False
            elif p == 27:
                self.reverse = False
            elif 30 <= p <= 37:
                self.fg = p
            elif 90 <= p <= 97:
                self.fg = p
            elif p == 39:
                self.fg = None
            elif 40 <= p <= 47:
                self.bg = p - 10
            elif p == 49:
                self.bg = None

    def feed(self, text: str):
        i = 0
        n = len(text)
        while i < n:
            ch = text[i]
            if ch == "\x1b":
                if i + 1 < n and text[i + 1] == "[":
                    j = i + 2
                    while j < n and not ("@" <= text[j] <= "~"):
                        j += 1
                    if j >= n:
                        return
                    final = text[j]
                    params = text[i + 2:j]
                    if final in "Hf":
                        parts = params.split(";") if params else []
                        r = int(parts[0]) if parts and parts[0].isdigit() else 1
                        c = int(parts[1]) if len(parts) > 1 and parts[1].isdigit() else 1
                        self.r = max(0, min(self.rows - 1, r - 1))
                        self.c = max(0, min(self.cols - 1, c - 1))
                    elif final == "K":
                        mode = int(params) if params.isdigit() else 0
                        if mode == 2:
                            start = 0
                        else:
                            start = self.c
                        for k in range(start, self.cols):
                            cell = self.grid[self.r][k]
                            cell[0] = " "
                    elif final == "J":
                        if params in ("2", "3"):
                            self.clear()
                    elif final == "m":
                        vals = []
                        for part in params.split(";"):
                            if part.isdigit():
                                vals.append(int(part))
                            else:
                                vals.append(0)
                        self.sgr(vals)
                    i = j + 1
                    continue
                i += 2
                continue
            if ch == "\r":
                self.c = 0
            elif ch == "\n":
                self.r = min(self.rows - 1, self.r + 1)
            elif ch == "\b":
                self.c = max(0, self.c - 1)
            elif ch >= " ":
                if 0 <= self.r < self.rows and 0 <= self.c < self.cols:
                    self.grid[self.r][self.c] = [ch, self.fg, self.bg, self.bold, self.dim, self.reverse]
                self.c += 1
            i += 1


def color_of(value):
    if value is None:
        return None
    return PALETTE.get(value, DEFAULT_FG)


def to_html(screen: Screen, caption: str, title: str) -> str:
    lines = []
    for row in screen.grid:
        cells = []
        # trim trailing spaces
        last = len(row) - 1
        while last >= 0 and row[last][0] == " " and row[last][1] is None and row[last][2] is None and not row[last][5]:
            last -= 1
        for k in range(last + 1):
            ch, fg, bg, bold, dim, rev = row[k]
            fgc = color_of(fg) or DEFAULT_FG
            bgc = color_of(bg)
            style = []
            if rev:
                style.append("background:%s;color:%s" % (fgc, DEFAULT_BG))
            else:
                if fg is not None:
                    style.append("color:%s" % fgc)
                if bg is not None:
                    style.append("background:%s" % bgc)
            if bold:
                style.append("font-weight:700")
            if dim:
                style.append("opacity:0.55")
            ch_h = html.escape(ch).replace(" ", "&nbsp;") if ch == " " else html.escape(ch)
            if style:
                cells.append('<span style="%s">%s</span>' % (";".join(style), ch_h))
            else:
                cells.append(ch_h)
        lines.append("".join(cells) or "&nbsp;")
    return f"""<!doctype html><html><head><meta charset="utf-8"><style>
html,body{{margin:0;padding:0;background:#0b1018}}
.frame{{padding:16px 18px 18px 18px}}
.caption{{font:600 15px -apple-system,'Helvetica Neue',sans-serif;color:#dbe4ff;margin:0 0 4px 2px}}
.sub{{font:400 12px -apple-system,'Helvetica Neue',sans-serif;color:#8b97ad;margin:0 0 12px 2px}}
pre{{margin:0;padding:14px 16px;background:{DEFAULT_BG};border-radius:10px;border:1px solid #22304a;
     font:13px/1.32 Menlo,'SF Mono',monospace;color:{DEFAULT_FG};white-space:pre;overflow:hidden;
     box-shadow:0 12px 32px rgba(0,0,0,.45)}}
</style></head><body><div class="frame">
<div class="caption">{html.escape(caption)}</div>
<div class="sub">{html.escape(title)}</div>
<pre>{chr(10).join(lines)}</pre>
</div></body></html>"""


def rasterise(html_text: str, out_png: str, width: int, height: int):
    tmpdir = tempfile.mkdtemp(prefix="cw-shot-")
    page = os.path.join(tmpdir, "shot.html")
    with open(page, "w", encoding="utf-8") as f:
        f.write(html_text)
    profile = os.path.join(tmpdir, "profile")
    cmd = [CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run",
           "--no-default-browser-check", f"--user-data-dir={profile}", "--force-device-scale-factor=2",
           f"--window-size={width},{height}", f"--screenshot={out_png}", "file://" + page]
    if os.path.exists(out_png):
        os.remove(out_png)
    for attempt in range(2):
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if os.path.exists(out_png) and os.path.getsize(out_png) > 1000:
            break
        time.sleep(0.5)
    shutil.rmtree(tmpdir, ignore_errors=True)
    if not os.path.exists(out_png):
        raise RuntimeError("chrome did not produce " + out_png)


class Pty:
    def __init__(self, args, rows, cols):
        self.rows, self.cols = rows, cols
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        env = dict(os.environ)
        env["TERM"] = "xterm-256color"
        self.proc = subprocess.Popen([BIN] + args, stdin=slave, stdout=slave, stderr=slave, env=env)
        os.close(slave)
        self.screen = Screen(rows, cols)

    def pump(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([self.master], [], [], 0.05)
            if self.master in r:
                try:
                    chunk = os.read(self.master, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                self.screen.feed(chunk.decode("utf-8", "replace"))

    def send(self, data: str, wait=0.35):
        os.write(self.master, data.encode())
        self.pump(wait)

    def close(self):
        try:
            if self.proc.poll() is None:
                self.proc.kill()
        except OSError:
            pass
        try:
            os.close(self.master)
        except OSError:
            pass


def shot(name, screen, caption, sub, outdir=OUT, pad_rows=0, pad_cols=0):
    rows = screen.rows + pad_rows
    cols = screen.cols + pad_cols
    html_text = to_html(screen, caption, sub)
    width = int(cols * 7.9 + 70)
    height = int(rows * 17.2 + 118)
    out_png = os.path.join(outdir, name + ".png")
    rasterise(html_text, out_png, width, height)
    print("wrote", out_png)


def main():
    global OUT
    if len(sys.argv) > 1:
        OUT = sys.argv[1]
    os.makedirs(OUT, exist_ok=True)
    demo = os.path.join(tempfile.mkdtemp(prefix="cw-demo-"), "demo.pcap")
    pcapgen.write_pcap(demo, pcapgen.build_demo_capture())

    # 1. TUI main view — DNS query selected
    t = Pty(["-r", demo, "--tui", "3"], 34, 118)
    try:
        t.pump(0.9)
        t.send("", 0.4)
        shot("tui-main", t.screen, "cwireshark TUI — packet list, detail tree and hex bytes",
             "cwireshark -r demo.pcap --tui 3   (33-packet demo capture: ARP, DNS, HTTP, TLS, ICMP, ICMPv6, VLAN)")
    finally:
        t.send("q")
        t.close()

    # 2. TUI with a display filter
    t = Pty(["-r", demo, "--tui"], 34, 118)
    try:
        t.pump(0.9)
        t.send("f")
        t.send("dns", 0.2)
        t.send("\r", 0.5)
        shot("tui-filter", t.screen, "cwireshark TUI — display filter `dns` applied",
             "filter prompt accepts Wireshark-syntax expressions: protocol, port/host shorthands, field comparisons")
    finally:
        t.send("q")
        t.close()

    # 3. TUI statistics overlay
    t = Pty(["-r", demo, "--tui"], 34, 118)
    try:
        t.pump(0.9)
        t.send("s", 0.5)
        shot("tui-stats", t.screen, "cwireshark TUI — protocol hierarchy statistics",
             "s opens statistics (1 summary · 2 hierarchy · 3 conversations · 4 endpoints · 5 IO)")
    finally:
        t.send("q")
        t.close()

    # 4. TUI follow TCP stream
    t = Pty(["-r", demo, "--tui"], 34, 118)
    try:
        t.pump(0.9)
        t.send("g")
        t.send("8\r", 0.5)
        t.send("F", 0.6)
        shot("tui-follow", t.screen, "cwireshark TUI — follow TCP stream",
             "F reassembles the selected packet's TCP conversation (segments split across packets are joined)")
    finally:
        t.send("q")
        t.close()

    # 5. CLI packet table
    t = Pty(["-r", demo], 36, 118)
    try:
        t.pump(1.0)
        shot("cli-table", t.screen, "cwireshark — packet list for the demo capture",
             "cwireshark -r demo.pcap   (colour-coded by protocol; Info column carries the summary)")
    finally:
        t.close()

    # 6. CLI statistics
    t = Pty(["-r", demo, "-z", "summary", "-z", "hierarchy", "-z", "conv"], 44, 118)
    try:
        t.pump(1.0)
        shot("cli-stats", t.screen, "cwireshark — statistics reports",
             "cwireshark -r demo.pcap -z summary -z hierarchy -z conv")
    finally:
        t.close()

    # 7. selftest
    t = Pty(["--selftest"], 26, 118)
    try:
        t.pump(1.0)
        shot("cli-selftest", t.screen, "cwireshark --selftest — built-in unit tests",
             "19 in-process tests: pcap/pcapng I/O, dissectors, filter engine, TCP reassembly, DNS name compression")
    finally:
        t.close()


if __name__ == "__main__":
    main()
