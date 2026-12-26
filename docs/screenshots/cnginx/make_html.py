#!/usr/bin/env python3
"""Render a captured terminal session as a self-contained terminal page.

Usage: python3 make_html.py session.txt out.html "window title"
"""
import html, sys
from pathlib import Path

src, out, title = sys.argv[1], sys.argv[2], sys.argv[3]
lines = Path(src).read_text(errors="replace").splitlines()
body = []
for ln in lines:
    esc = html.escape(ln)
    if ln.startswith("$ "):
        body.append(f'<span class="p">$</span> <span class="cmd">{html.escape(ln[2:])}</span>')
    elif ln.startswith("HTTP/1.1") or ln.startswith("cnginx:"):
        body.append(f'<span class="ok">{esc}</span>')
    elif "Index of" in ln or "<a href" in ln:
        body.append(f'<span class="dim">{esc}</span>')
    else:
        body.append(esc)
page = f"""<!doctype html><html><head><meta charset="utf-8"><title>{html.escape(title)}</title>
<style>
  html,body {{ margin:0; background:#15171c; font-family: -apple-system, system-ui, sans-serif; }}
  .win {{ width:1180px; min-height:720px; margin:0; background:#0d1014; display:flex; flex-direction:column; }}
  .bar {{ height:34px; background:#22262d; display:flex; align-items:center; padding:0 14px; gap:8px; }}
  .dot {{ width:12px; height:12px; border-radius:50%; display:inline-block; }}
  .r {{ background:#ff5f57; }} .y {{ background:#febc2e; }} .g {{ background:#28c840; }}
  .t {{ color:#9aa4b2; font-size:13px; margin-left:10px; font-weight:600; }}
  pre {{ margin:0; padding:18px 20px; color:#d7dde6; font: 12.5px/1.38 "SF Mono", Menlo, monospace; white-space:pre-wrap; word-break:break-all; overflow:hidden; flex:1; }}
  .p {{ color:#7ee787; font-weight:700; }} .cmd {{ color:#e6edf3; font-weight:600; }}
  .ok {{ color:#79c0ff; }} .dim {{ color:#9aa4b2; }}
</style></head><body>
<div class="win">
  <div class="bar"><span class="dot r"></span><span class="dot y"></span><span class="dot g"></span><span class="t">{html.escape(title)}</span></div>
  <pre>{chr(10).join(body)}</pre>
</div></body></html>"""
Path(out).write_text(page)
print("wrote", out)
