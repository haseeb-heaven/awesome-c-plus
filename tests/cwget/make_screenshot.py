#!/usr/bin/env python3
"""Capture a real cwget terminal session (via a pty) and render it to PNG.

The session runs the built binary against the local fixture server; the
progress bars are captured from a real TTY (the `script` utility supplies the
pty).  The captured text is rendered to an SVG and converted with
rsvg-convert (or ImageMagick) into docs/screenshots/cwget/session.png.

Usage: python3 tests/cwget/make_screenshot.py
"""

import html
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
BIN = os.path.join(ROOT, "apps", "cwget", "bin", "cwget")
SERVER = os.path.join(HERE, "range_server.py")
OUT_DIR = os.path.join(ROOT, "docs", "screenshots", "cwget")
OUT_PNG = os.path.join(OUT_DIR, "session.png")

ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07]*\x07|\x1b[()][A-Za-z0-9]|\x00")


def start_server():
    proc = subprocess.Popen([sys.executable, SERVER], stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, text=True)
    line = proc.stdout.readline()
    if not line.startswith("PORT "):
        proc.kill()
        raise RuntimeError("server did not start")
    return proc, int(line.split()[1])


def build_session(base):
    return f"""#!/bin/bash
cd "$(dirname "$0")"
echo '$ cwget --version'
{BIN} --version | head -1
echo
echo '$ cwget -O demo.bin http://127.0.0.1:{{PORT}}/slow/demo.bin?size=3145728&rate=2621440'
{BIN} -O demo.bin 'http://{base}/slow/demo.bin?size=3145728&rate=2621440'
echo
echo '$ cwget --segments 4 -O big.bin http://127.0.0.1:{{PORT}}/slow/big.bin?size=4194304&rate=2621440'
{BIN} --segments 4 --min-segment-size 65536 -O big.bin 'http://{base}/slow/big.bin?size=4194304&rate=2621440'
echo
echo '$ cwget -c -O resumed.bin http://127.0.0.1:{{PORT}}/file/resumed.bin?size=524288'
python3 - <<'PY'
import hashlib
block = hashlib.sha256(b'cwget-payload-0').digest()
out = b''; c = 0
while len(out) < 524288:
    out += hashlib.sha256(block + c.to_bytes(4, 'big')).digest(); c += 1
open('resumed.bin', 'wb').write(out[:200000])
PY
{BIN} -c -O resumed.bin 'http://{base}/file/resumed.bin?size=524288'
echo
echo '$ cwget --mirror=... -O mirror.bin http://127.0.0.1:{{PORT}}/status/503'
{BIN} --tries 1 --mirror='http://{base}/file/mirror.bin?size=262144' -O mirror.bin 'http://{base}/status/503'
echo
echo '$ cwget --json -O small.bin http://127.0.0.1:{{PORT}}/file/small.bin?size=131072'
{BIN} --json -O small.bin 'http://{base}/file/small.bin?size=131072'
echo
echo '$ cwget -O missing.bin http://127.0.0.1:{{PORT}}/status/404'
{BIN} --tries 1 -O missing.bin 'http://{base}/status/404' 2>&1
echo
echo '$ cwget --selftest | tail -2'
{BIN} --selftest | tail -2
"""


def clean_terminal(raw):
    text = ANSI_RE.sub("", raw)
    lines = []
    buf = []
    for ch in text:
        if ch == "\r":
            buf = []
        elif ch == "\n":
            lines.append("".join(buf).rstrip())
            buf = []
        elif ch == "\b":
            if buf:
                buf.pop()
        else:
            buf.append(ch)
    if buf:
        lines.append("".join(buf).rstrip())
    lines = [l for l in lines if l.strip() != ""]
    # The pty turned each bar redraw (\r) into its own line; keep the first and
    # last frame of each run and split a trailing "saved ..." back onto its own line.
    split = []
    for l in lines:
        idx = l.find("saved '")
        if idx > 0 and ("ETA" in l or "B/s" in l):
            split.append(l[:idx].rstrip())
            split.append(l[idx:])
        else:
            split.append(l)
    out = []
    bar_run = []
    for l in split:
        is_bar = ("%" in l and "[" in l and "]" in l) or l.endswith("B/s")
        if is_bar:
            bar_run.append(l)
        else:
            if bar_run:
                out.append(bar_run[0])
                if len(bar_run) > 1:
                    out.append(bar_run[-1])
                bar_run = []
            out.append(l)
    if bar_run:
        out.append(bar_run[0])
        if len(bar_run) > 1:
            out.append(bar_run[-1])
    return out


def modest_len(lines, limit=44):
    if len(lines) <= limit:
        return lines
    head = lines[: limit - 5]
    tail = lines[-4:]
    return head + ["  ..."] + tail


def color_for(line):
    if line.startswith("$ "):
        return "#7ee787", "#e6edf3"
    if "cwget:" in line:
        return "#ff7b72", "#ff7b72"
    if line.startswith("saved") or line.startswith("skipped") or line.startswith("already"):
        return "#7ee787", "#7ee787"
    if line.startswith("{"):
        return "#a5d6ff", "#a5d6ff"
    if line.startswith("ok ") or line.startswith("# selftest"):
        return "#d2a8ff", "#d2a8ff"
    if "[" in line and ("#" in line or "-" in line) and "%" in line:
        return "#79c0ff", "#79c0ff"
    if line.startswith("cwget "):
        return "#e6edf3", "#f0f6fc"
    return "#c9d1d9", "#c9d1d9"


def render_svg(lines, path):
    font_size = 14
    line_h = 21
    pad = 22
    max_chars = max(len(l) for l in lines)
    char_w = 8.4
    width = int(pad * 2 + max_chars * char_w)
    height = int(pad * 2 + len(lines) * line_h + 26)
    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}">',
        f'<rect width="{width}" height="{height}" rx="12" fill="#0d1117"/>',
        f'<rect x="0" y="0" width="{width}" height="34" rx="12" fill="#161b22"/>',
        '<circle cx="22" cy="17" r="6" fill="#ff5f56"/>',
        '<circle cx="42" cy="17" r="6" fill="#ffbd2e"/>',
        '<circle cx="62" cy="17" r="6" fill="#27c93f"/>',
        f'<text x="{width / 2}" y="22" text-anchor="middle" font-family="Menlo, DejaVu Sans Mono, monospace" '
        f'font-size="12" fill="#8b949e">cwget — Modern C+ download manager (fixture server on 127.0.0.1)</text>',
    ]
    y = 34 + pad + 12
    for line in lines:
        if line.startswith("$ "):
            parts.append(
                f'<text x="{pad}" y="{y}" font-family="Menlo, DejaVu Sans Mono, monospace" '
                f'font-size="{font_size}" fill="#7ee787">$</text>'
                f'<text x="{pad + char_w * 2}" y="{y}" font-family="Menlo, DejaVu Sans Mono, monospace" '
                f'font-size="{font_size}" fill="#e6edf3">{html.escape(line[2:])}</text>')
        else:
            _, fg = color_for(line)
            parts.append(
                f'<text x="{pad}" y="{y}" font-family="Menlo, DejaVu Sans Mono, monospace" '
                f'font-size="{font_size}" fill="{fg}">{html.escape(line)}</text>')
        y += line_h
    parts.append("</svg>")
    with open(path, "w") as f:
        f.write("\n".join(parts))
    return width, height


def main():
    if not os.path.isfile(BIN):
        subprocess.run(["bash", os.path.join(ROOT, "apps", "cwget", "build.sh")], check=True,
                       stdout=subprocess.DEVNULL)
    os.makedirs(OUT_DIR, exist_ok=True)
    srv, port = start_server()
    tmp = tempfile.mkdtemp(prefix="cwget-shot-")
    try:
        script = os.path.join(tmp, "session.sh")
        body = build_session(f"127.0.0.1:{port}").replace("{PORT}", str(port))
        with open(script, "w") as f:
            f.write(body)
        capture = os.path.join(tmp, "capture.txt")
        env = dict(os.environ)
        env["COLUMNS"] = "150"
        env["LINES"] = "60"
        env["TERM"] = "xterm-256color"
        subprocess.run(["script", "-q", capture, "bash", script], cwd=tmp, env=env,
                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=120)
        raw = open(capture, "r", errors="replace").read()
        lines = clean_terminal(raw)
        lines = modest_len(lines, 46)
        svg = os.path.join(tmp, "session.svg")
        w, h = render_svg(lines, svg)
        png_ok = False
        if shutil.which("rsvg-convert"):
            r = subprocess.run(["rsvg-convert", "-w", str(min(w, 1720)), "-o", OUT_PNG, svg])
            png_ok = r.returncode == 0
        if not png_ok and shutil.which("magick"):
            r = subprocess.run(["magick", svg, OUT_PNG])
            png_ok = r.returncode == 0
        if not png_ok:
            raise RuntimeError("no SVG rasteriser found (install rsvg-convert or ImageMagick)")
        print(f"wrote {OUT_PNG} ({w}x{h} source SVG, {len(lines)} lines)")
        for l in lines:
            print("  |", l)
    finally:
        srv.terminate()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
