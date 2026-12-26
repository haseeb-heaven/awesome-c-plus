#!/usr/bin/env python3
"""Render cmc terminal frames into PNG screenshots for docs/screenshots/cmc/.

Each screenshot is a real frame produced by the cmc binary (`--snapshot --ansi`
or `--script ... --ansi`), converted through a tiny ANSI -> HTML renderer and
captured with headless Google Chrome.

Usage: python3 benchmarks/cmc/make_screenshots.py
"""
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
APP = os.path.join(ROOT, "apps", "cmc")
BIN = os.path.join(APP, "bin", "cmc")
OUT = os.path.join(ROOT, "docs", "screenshots", "cmc")
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"

ANSI_COLORS = ["#1b1f27", "#e05561", "#8cc265", "#d5a04a", "#4aa5f0", "#c162de", "#42b3c2", "#d8dee9"]
ANSI_BRIGHT = ["#4b5263", "#ff616e", "#a5e075", "#f0c674", "#4aa5f0", "#de7dff", "#61d5e4", "#ffffff"]


class Cell:
    __slots__ = ("ch", "fg", "bg", "bold", "dim", "italic", "under", "rev")

    def __init__(self, ch=" "):
        self.ch = ch
        self.fg = None
        self.bg = None
        self.bold = False
        self.dim = False
        self.italic = False
        self.under = False
        self.rev = False


class Screen:
    def __init__(self, w, h):
        self.w = w
        self.h = h
        self.grid = [[Cell() for _ in range(w)] for _ in range(h)]
        self.x = 0
        self.y = 0
        self.fg = None
        self.bg = None
        self.bold = False
        self.dim = False
        self.italic = False
        self.under = False
        self.rev = False

    def feed(self, s):
        i = 0
        while i < len(s):
            c = s[i]
            if c == "\x1b":
                m = re.match(r"\x1b\[([0-9;]*)([A-Za-z])", s[i:])
                if not m:
                    i += 1
                    continue
                params = [int(p) if p else 0 for p in m.group(1).split(";")] if m.group(1) else [0]
                final = m.group(2)
                if final in "Hf":
                    row = params[0] if len(params) > 0 and params[0] else 1
                    col = params[1] if len(params) > 1 and params[1] else 1
                    self.y = max(0, min(self.h - 1, row - 1))
                    self.x = max(0, min(self.w - 1, col - 1))
                elif final == "J" and params[0] in (2, 0):
                    self.grid = [[Cell() for _ in range(self.w)] for _ in range(self.h)]
                elif final == "m":
                    self.apply_sgr(params)
                i += len(m.group(0))
                continue
            if c == "\r":
                self.x = 0
            elif c == "\n":
                self.y = min(self.h - 1, self.y + 1)
            elif ord(c) >= 32:
                if 0 <= self.y < self.h and 0 <= self.x < self.w:
                    cell = self.grid[self.y][self.x]
                    cell.ch = c
                    cell.fg, cell.bg = self.fg, self.bg
                    cell.bold, cell.dim, cell.italic, cell.under, cell.rev = (
                        self.bold, self.dim, self.italic, self.under, self.rev)
                self.x += 1
            i += 1

    def apply_sgr(self, params):
        if not params:
            params = [0]
        j = 0
        while j < len(params):
            p = params[j]
            if p == 0:
                self.fg = self.bg = None
                self.bold = self.dim = self.italic = self.under = self.rev = False
            elif p == 1:
                self.bold = True
            elif p == 2:
                self.dim = True
            elif p == 3:
                self.italic = True
            elif p == 4:
                self.under = True
            elif p == 7:
                self.rev = True
            elif p == 39:
                self.fg = None
            elif p == 49:
                self.bg = None
            elif 30 <= p <= 37:
                self.fg = ANSI_COLORS[p - 30]
            elif 90 <= p <= 97:
                self.fg = ANSI_BRIGHT[p - 90]
            elif 40 <= p <= 47:
                self.bg = ANSI_COLORS[p - 40]
            elif 100 <= p <= 107:
                self.bg = ANSI_BRIGHT[p - 100]
            j += 1

    def html(self):
        rows = []
        for row in self.grid:
            out = []
            cur = None
            buf = []
            for cell in row:
                style = "".join([
                    "color:%s;" % (cell.fg or "#d8dee9"),
                    "background:%s;" % (cell.bg or "transparent"),
                    "font-weight:bold;" if cell.bold else "",
                    "opacity:0.6;" if cell.dim else "",
                    "font-style:italic;" if cell.italic else "",
                    "text-decoration:underline;" if cell.under else "",
                ])
                if cell.rev:
                    fg = cell.bg or "#d8dee9"
                    bg = cell.fg or "#1b1f27"
                    style = "color:%s;background:%s;font-weight:bold;" % (fg, bg)
                if style != cur:
                    if buf:
                        out.append(cur_span(cur, buf))
                    buf = [cell.ch]
                    cur = style
                else:
                    buf.append(cell.ch)
            if buf:
                out.append(cur_span(cur, buf))
            rows.append('<div class="row">' + "".join(out) + "</div>")
        return "".join(rows)


def cur_span(style, chars):
    text = "".join(chars).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
    if not text.strip():
        text = text.replace(" ", "&nbsp;")
    return '<span style="%s">%s</span>' % (style, text)


def page(body, title):
    return """<!doctype html><html><head><meta charset="utf-8"><title>%s</title>
<style>
  html,body { margin:0; background:#0b0e14; }
  .term { font-family: "Menlo", "SF Mono", monospace; font-size: 15px; line-height: 20px;
          padding: 14px 16px; color:#d8dee9; background:#0b0e14; display:inline-block;
          white-space: pre; letter-spacing: 0.2px; }
  .row { white-space: pre; height: 20px; line-height: 20px; }
  .bar { height: 26px; background:#1c2129; display:flex; align-items:center; padding-left:12px;
         color:#8b93a7; font: 12px "Menlo", monospace; }
  .dot { width:11px; height:11px; border-radius:50%%; display:inline-block; margin-right:6px; }
</style></head><body><div class="bar"><span class="dot" style="background:#ff5f57"></span><span class="dot" style="background:#febc2e"></span><span class="dot" style="background:#28c840"></span><span style="margin-left:10px">%s — cmc</span></div><div class="term">%s</div></body></html>""" % (title, title, body)


def capture(html_path, png_path, w, h):
    profile = tempfile.mkdtemp(prefix="cmc-chrome-")
    cmd = [CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
           "--no-first-run", "--no-default-browser-check", "--disable-extensions",
           "--user-data-dir=" + profile,
           "--window-size=%d,%d" % (w, h),
           "--screenshot=" + png_path, "file://" + html_path]
    ok = False
    for _ in range(3):
        r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if r.returncode == 0 and os.path.exists(png_path):
            ok = True
            break
    shutil.rmtree(profile, ignore_errors=True)
    if not ok:
        raise RuntimeError("Chrome screenshot failed for " + png_path)


def frame(args, w=120, h=32, env=None):
    p = subprocess.run([BIN] + args + ["--ansi", "--width", str(w), "--height", str(h)],
                       capture_output=True, text=True, env=env, check=True)
    sc = Screen(w, h)
    sc.feed(p.stdout)
    return sc.html()


def main():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True, cwd=APP)
    if not os.path.exists(CHROME):
        print("Chrome not found at", CHROME)
        return 1
    os.makedirs(OUT, exist_ok=True)
    tmp = "/tmp/cmc-shots"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    left = os.path.join(tmp, "projects", "awesome-c-plus")
    right = os.path.join(tmp, "projects", "backup")
    os.makedirs(os.path.join(left, "apps", "cmc", "src"))
    os.makedirs(os.path.join(left, "apps", "uq", "src"))
    os.makedirs(os.path.join(left, "docs", "screenshots"))
    os.makedirs(os.path.join(left, ".git"))
    os.makedirs(right)
    for name, text in {
        "README.md": ("# awesome-c-plus\n\n"
                      "A showcase of real applications written in the Modern C+ language.\n\n"
                      "## Projects\n\n"
                      "* apps/cmc - dual-pane terminal file manager\n"
                      "* apps/cat (cata) - TUI framework samples\n"
                      "* apps/cfd - fast duplicate finder\n"
                      "* apps/cdu - disk usage explorer\n"
                      "* apps/cjq - JSON query tool\n\n"
                      "## Build\n\n"
                      "    export PATH=\"$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH\"\n"
                      "    bash apps/cmc/build.sh --release\n\n"
                      "## Test\n\n"
                      "    python3 -m unittest tests/cmc/test_cmc.py\n\n"
                      "## Layout\n\n"
                      "    apps/<project>/src      C+ sources\n"
                      "    tests/<project>/        end-to-end tests\n"
                      "    benchmarks/<project>/   measured numbers\n"
                      "    docs/screenshots/       screenshots\n"),
        "LICENSE": "MIT License\n",
        "apps/cmc/src/main.cp": "/* cmc entry point */\n#include \"app.hp\"\n\nint main(int argc, char **argv) {\n    App app;\n    app_init(&app, \".\", \".\");\n    return run_interactive(&app);\n}\n",
        "apps/cmc/src/app.hp": "// dual-pane TUI: rendering, key handling, operations\n",
        "apps/cmc/README.md": "# cmc — dual-pane file manager\n",
        "apps/uq/src/uq.cp": "// JSON / YAML / TOML / XML\n",
        "docs/screenshots/cmc/panels.png": "",
    }.items():
        p = os.path.join(left, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)
    os.makedirs(os.path.join(right, "2026-12-26"), exist_ok=True)
    for name in ("archive.zip", "backup.tar.gz", "notes.txt"):
        with open(os.path.join(right, name), "w") as f:
            f.write("x" * 1024)
    with zipfile.ZipFile(os.path.join(left, "release-v1.0.0.zip"), "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("bin/cmc", "binary\n")
        zf.writestr("bin/catatui", "binary\n")
        zf.writestr("README.md", "# release\n")
    os.utime(os.path.join(left, "README.md"), (1766000000, 1766000000))
    env = dict(os.environ)
    env["HOME"] = os.path.join(tmp, "home")
    os.makedirs(env["HOME"], exist_ok=True)
    common = ["--left", left, "--right", right]
    cols, rows = 108, 30
    px_w = int(cols * 9.4) + 56
    px_h = int(rows * 20) + 26 + 28 + 4
    shots = [
        ("panels.png", frame(["--snapshot"] + common, w=cols, h=rows, env=env)),
        ("menu.png", frame(["--script", "f9 down down down down"] + common, w=cols, h=rows, env=env)),
        ("viewer.png", frame(["--script", "home down down down down f3"] + common, w=cols, h=rows, env=env)),
        ("editor.png", frame(["--script", 'home down down down down f4 c-e type:"  [edited in cmc]" down down c-e type:" +60 apps"'] + common, w=cols, h=rows, env=env)),
        ("archive.png", frame(["--script", "end enter"] + common, w=cols, h=rows, env=env)),
        ("hotlist.png", frame(["--script", "c-backslash"] + common, w=cols, h=rows, env=env)),
        ("confirm.png", frame(["--script", "home down f8"] + common, w=cols, h=rows, env=env)),
    ]
    for name, body in shots:
        html_path = os.path.join(tmp, name + ".html")
        with open(html_path, "w") as f:
            f.write(page(body, name.replace(".png", "")))
        capture(html_path, os.path.join(OUT, name), px_w, px_h)
        print("wrote", os.path.join(OUT, name))
    shutil.rmtree(tmp, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
