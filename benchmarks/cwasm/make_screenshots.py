#!/usr/bin/env python3
"""Render terminal sessions of cwasm into PNG screenshots for docs/screenshots/cwasm/.

Runs the release binary, captures its real stdout, and renders the text into a
terminal-style HTML page captured with headless Google Chrome.

Usage: python3 benchmarks/cwasm/make_screenshots.py
"""
import html
import os
import shutil
import subprocess
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
APP = os.path.join(ROOT, "apps", "cwasm")
BIN = os.path.join(APP, "bin", "cwasm")
OUT = os.path.join(ROOT, "docs", "screenshots", "cwasm")
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"


def run(args, cwd=ROOT):
    r = subprocess.run([BIN] + args, cwd=cwd, capture_output=True, text=True)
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
      pre { margin: 0; padding: 18px 22px; color: #d6dbe6; font-size: 14px; line-height: 1.42; white-space: pre-wrap; word-break: break-word; }
      .cmd { color: #7ee787; }
      .dim { color: #8b93a7; }
      .ok { color: #56d364; font-weight: 600; }
      .err { color: #ff7b72; }
      .key { color: #79c0ff; }
      .ban { color: #e3b341; }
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
    cmd = [
        CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
        f"--window-size={width},{height}", f"--screenshot={png_path}", url,
    ]
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def cmd_lines(prompt, output, next_prompt="$"):
    lines = [(None, prompt), ("none", output), ("none", ""), ("cmd", next_prompt)]
    return lines


def main():
    os.makedirs(OUT, exist_ok=True)
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], cwd=APP, check=True)

    # shot 1: validate the whole web/wasm corpus
    lines = []
    for name in sorted(os.listdir(os.path.join(ROOT, "web", "wasm"))):
        if not name.endswith(".wasm"):
            continue
        out = run(["validate", os.path.join("web", "wasm", name)])
        lines.append(("cmd", f"$ cwasm validate web/wasm/{name}"))
        lines.append(("ok" if "valid WebAssembly" in out else "err", out))
    lines.append(("cmd", "$ cwasm --selftest"))
    lines.append(("ok", run(["--selftest"])))
    html_path = os.path.join(tempfile.gettempdir(), "cwasm-validate.html")
    with open(html_path, "w") as f:
        f.write(page("cwasm — validate web/wasm", lines))
    capture(html_path, os.path.join(OUT, "validate-corpus.png"), 980, 760)
    print("wrote", os.path.join(OUT, "validate-corpus.png"))

    # shot 2: inspect + stats of snake.wasm
    lines = [
        ("cmd", "$ cwasm inspect web/wasm/snake.wasm"),
        (None, run(["inspect", "web/wasm/snake.wasm"])),
        (None, ""),
        ("cmd", "$ cwasm stats web/wasm/snake.wasm"),
        (None, run(["stats", "web/wasm/snake.wasm"])),
    ]
    html_path = os.path.join(tempfile.gettempdir(), "cwasm-inspect.html")
    with open(html_path, "w") as f:
        f.write(page("cwasm — inspect and stats", lines))
    capture(html_path, os.path.join(OUT, "inspect-stats.png"), 980, 900)
    print("wrote", os.path.join(OUT, "inspect-stats.png"))

    # shot 3: disassembly of one function (compact view: module header, funcs, data)
    def compact(wat):
        out = []
        skip_exports = False
        for line in wat.splitlines():
            if line.startswith("  (export"):
                if not skip_exports:
                    out.append("  (export ...)")
                skip_exports = True
                continue
            if line.startswith("  (type") or line.startswith("  (table") or line.startswith("  (memory") \
                    or line.startswith("  (global") or line.startswith("  (func") or line.startswith("    ") \
                    or line.startswith("  )") or line.startswith("  (data") or line.startswith("  ;;") \
                    or line.startswith("(module") or line.startswith(")"):
                out.append(line)
        return "\n".join(out)
    lines = [
        ("cmd", "$ cwasm disassemble web/wasm/snake.wasm --func 11"),
        (None, compact(run(["disassemble", "web/wasm/snake.wasm", "--func", "11"]))),
        (None, ""),
        ("cmd", "$ cwasm disassemble web/wasm/snake.wasm --func 9"),
        (None, compact(run(["disassemble", "web/wasm/snake.wasm", "--func", "9"]))),
    ]
    html_path = os.path.join(tempfile.gettempdir(), "cwasm-disasm.html")
    with open(html_path, "w") as f:
        f.write(page("cwasm — WAT-like disassembly", lines))
    capture(html_path, os.path.join(OUT, "disassemble.png"), 980, 760)
    print("wrote", os.path.join(OUT, "disassemble.png"))

    # shot 4: notes + negative diagnostics + recode
    bad = os.path.join(tempfile.gettempdir(), "cwasm-bad.wasm")
    with open(bad, "wb") as f:
        f.write(open(os.path.join(ROOT, "web", "wasm", "snake.wasm"), "rb").read()[:600])
    recoded = os.path.join(tempfile.gettempdir(), "cwasm-snake-canon.wasm")
    rec = run(["recode", "web/wasm/snake.wasm", "-o", recoded])
    lines = [
        ("cmd", "$ cwasm notes web/wasm/snake.wasm"),
        (None, run(["notes", "web/wasm/snake.wasm"])),
        (None, ""),
        ("cmd", "$ cwasm validate truncated.wasm"),
        ("err", run(["validate", bad])),
        (None, ""),
        ("cmd", "$ cwasm recode web/wasm/snake.wasm -o snake-canon.wasm"),
        (None, rec),
        ("cmd", "$ cwasm recode --check snake-canon.wasm"),
        (None, run(["recode", "--check", recoded])),
    ]
    html_path = os.path.join(tempfile.gettempdir(), "cwasm-notes.html")
    with open(html_path, "w") as f:
        f.write(page("cwasm — notes, diagnostics, recode", lines))
    capture(html_path, os.path.join(OUT, "notes-recode.png"), 980, 680)
    print("wrote", os.path.join(OUT, "notes-recode.png"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
