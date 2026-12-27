#!/usr/bin/env python3
"""Render real cprof sessions into PNG screenshots for docs/screenshots/cprof/.

Runs the release binary on the deterministic C+ burn fixture, captures its
stdout, and renders the text into a terminal-style HTML page captured with
headless Google Chrome. The flame graph screenshot is the actual SVG written
by `cprof run --flamegraph`.

Usage: python3 benchmarks/cprof/make_screenshots.py
"""
import html
import os
import shutil
import subprocess
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
APP = os.path.join(ROOT, "apps", "cprof")
BIN = os.path.join(APP, "bin", "cprof")
FIXTURE_SRC = os.path.join(ROOT, "tests", "cprof", "fixtures", "burn.cp")
OUT = os.path.join(ROOT, "docs", "screenshots", "cprof")
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"


def find_cplus():
    env = os.environ.get("CPLUS")
    if env and os.path.exists(env):
        return env
    for c in (os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin/c+"),
              os.path.expanduser("~/.capy/work/cplus-sdk/bin/c+")):
        if os.path.exists(c):
            return c
    return shutil.which("c+")


def run(args, cwd=None):
    r = subprocess.run([BIN] + args, cwd=cwd or ROOT, capture_output=True, text=True)
    text = r.stdout
    if r.stderr:
        text += r.stderr
    return text.rstrip("\n")


def page(title, lines):
    parts = []
    parts.append("<!doctype html><html><head><meta charset='utf-8'><style>")
    parts.append("""
      * { box-sizing: border-box; }
      body { margin: 0; background: #0b0d12; font-family: 'SF Mono', Menlo, Consolas, monospace; }
      .win { margin: 0; width: 100vw; min-height: 100vh; background: #10131a; }
      .bar { height: 34px; background: #1a1f2b; display: flex; align-items: center; padding: 0 14px; }
      .dot { width: 12px; height: 12px; border-radius: 50%; margin-right: 8px; display: inline-block; }
      .r { background: #ff5f57; } .y { background: #febc2e; } .g { background: #28c840; }
      .title { color: #8b93a7; font-size: 13px; margin-left: 10px; }
      pre { margin: 0; padding: 18px 22px; color: #d6dbe6; font-size: 13.5px; line-height: 1.40; white-space: pre-wrap; word-break: break-word; }
      .cmd { color: #7ee787; }
      .dim { color: #8b93a7; }
      .ok { color: #56d364; font-weight: 600; }
      .err { color: #ff7b72; }
      .key { color: #79c0ff; }
    """)
    parts.append("</style></head><body><div class='win'><div class='bar'>")
    parts.append("<span class='dot r'></span><span class='dot y'></span><span class='dot g'></span>")
    parts.append(f"<span class='title'>{html.escape(title)}</span></div><pre>")
    for kind, text in lines:
        cls = kind if kind else ""
        esc = html.escape(text)
        if cls:
            parts.append(f"<span class='{cls}'>{esc}</span>\n")
        else:
            parts.append(esc + "\n")
    parts.append("</pre></div></body></html>")
    return "".join(parts)


def capture(html_path, png_path, width, height):
    url = "file://" + html_path
    profile = tempfile.mkdtemp(prefix="cprof-chrome-")
    cmd = [
        CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
        f"--user-data-dir={profile}",
        f"--window-size={width},{height}", f"--screenshot={png_path}", url,
    ]
    subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # Chrome's headless teardown can exit non-zero on macOS after writing the
    # PNG; accept that as long as the image was produced.
    if not os.path.exists(png_path) or os.path.getsize(png_path) == 0:
        raise RuntimeError(f"headless Chrome did not write {png_path}")


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], cwd=APP, check=True)
    cplus = find_cplus()
    workdir = tempfile.mkdtemp(prefix="cprof-shots-")
    fixture = os.path.join(workdir, "burn")
    subprocess.run([cplus, FIXTURE_SRC, "--release", "--default", "--no-werror",
                    "--sanitize=none", "-o", fixture], cwd=workdir, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # shot 1: text table + call tree (relative path keeps the report header clean)
    out = run(["run", "--top", "10", "--tree", "./burn", "14"], cwd=workdir)
    lines = [
        ("cmd", "$ cprof run --top 10 --tree ./burn 14"),
        (None, out),
    ]
    hp = os.path.join(tempfile.gettempdir(), "cprof-text.html")
    with open(hp, "w") as f:
        f.write(page("cprof — sampling CPU profile with call tree", lines))
    capture(hp, os.path.join(OUT, "profile-text.png"), 1000, 720)
    print("wrote", os.path.join(OUT, "profile-text.png"))

    # shot 2: folded stacks + svg flame graph path
    svg = os.path.join(OUT, "flamegraph.svg")
    folded = run(["run", "--folded", "./burn", "14"], cwd=workdir)
    run(["run", "--json", "--flamegraph", svg, "./burn", "14"], cwd=workdir)
    json_out = run(["run", "--json", "./burn", "14"], cwd=workdir)
    jlines = json_out.splitlines()
    trimmed = "\n".join(jlines[:26] + (["  ..."] if len(jlines) > 26 else []))
    lines = [
        ("cmd", "$ cprof run --folded ./burn 14"),
        (None, folded),
        (None, ""),
        ("cmd", "$ cprof run --json ./burn 14   # truncated"),
        (None, trimmed),
    ]
    hp = os.path.join(tempfile.gettempdir(), "cprof-formats.html")
    with open(hp, "w") as f:
        f.write(page("cprof — folded stacks and JSON output", lines))
    capture(hp, os.path.join(OUT, "folded-json.png"), 1000, 820)
    print("wrote", os.path.join(OUT, "folded-json.png"))

    # shot 3: the actual generated SVG flame graph
    hp = os.path.join(tempfile.gettempdir(), "cprof-flame.html")
    svg_text = open(svg).read()
    with open(hp, "w") as f:
        f.write(f"<!doctype html><html><body style='margin:0;background:#10131a'>{svg_text}</body></html>")
    capture(hp, os.path.join(OUT, "flamegraph.png"), 1200, 340)
    print("wrote", os.path.join(OUT, "flamegraph.png"))

    # shot 4: selftest
    st = run(["--selftest"])
    lines = [
        ("cmd", "$ cprof --selftest"),
        ("ok", st),
        (None, ""),
        ("cmd", "$ cprof --version"),
        (None, run(["--version"])),
    ]
    hp = os.path.join(tempfile.gettempdir(), "cprof-selftest.html")
    with open(hp, "w") as f:
        f.write(page("cprof — built-in self test", lines))
    capture(hp, os.path.join(OUT, "selftest.png"), 760, 180)
    print("wrote", os.path.join(OUT, "selftest.png"))

    shutil.rmtree(workdir, ignore_errors=True)


if __name__ == "__main__":
    main()
