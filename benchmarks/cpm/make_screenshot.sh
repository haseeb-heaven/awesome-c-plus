#!/usr/bin/env bash
# Regenerates docs/screenshots/cpm/session.png from a real cpm session.
# Requires wkhtmltoimage (used only to render the captured terminal text).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/docs/screenshots/cpm/session.png"
[ -x "$ROOT/apps/cpm/bin/cpm" ] || bash "$ROOT/apps/cpm/build.sh" >/dev/null
mkdir -p "$ROOT/docs/screenshots/cpm"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
export PATH="$ROOT/apps/cpm/bin:$PATH"
LOG="$TMP/session.txt"
: > "$LOG"
run() {
  echo "\$ $*" >> "$LOG"
  ( eval "$*" ) >> "$LOG" 2>&1 || true
}

REG="$TMP/registry"
mkdir -p "$REG" "$TMP/pkgs"
# package: clog 1.2.0 (depends on cbase ^1.0.0)
mkdir -p "$TMP/pkgs/clog/src" "$TMP/pkgs/clog/include"
cat > "$TMP/pkgs/clog/cplus.json" <<'EOF'
{"name":"clog","version":"1.2.0","description":"Structured logging for C+","dependencies":{"cbase":"^1.0.0"}}
EOF
echo 'int clog_write(const char *s);' > "$TMP/pkgs/clog/include/clog.h"
echo 'int clog_write(const char *s) { return 0; }' > "$TMP/pkgs/clog/src/clog.cp"
mkdir -p "$TMP/pkgs/cbase/src" "$TMP/pkgs/cbase/include"
cat > "$TMP/pkgs/cbase/cplus.json" <<'EOF'
{"name":"cbase","version":"1.4.0","description":"Base utilities for C+","dependencies":{}}
EOF
echo 'int cbase_version(void);' > "$TMP/pkgs/cbase/include/cbase.h"
echo 'int cbase_version(void) { return 140; }' > "$TMP/pkgs/cbase/src/cbase.cp"

cd "$TMP"
run "cd pkgs/cbase && cpm publish --registry ../../registry"
run "cd pkgs/clog && cpm publish --registry ../../registry"
run "cpm init app --name demo-app --registry ../registry"
run "cd app && cpm add clog"
run "cd app && cpm list"
run "cd app && cpm explain"
run "cd app && cpm outdated"
run "cd app && head -8 vendor/cpm_deps.h | tail -4"
run "cd app && cpm pack"
run "cpm --selftest | tail -3"

python3 - "$LOG" "$TMP/session.html" <<'PY'
import html, sys
text = open(sys.argv[1], encoding="utf-8").read()
lines = []
for line in text.rstrip("\n").splitlines():
    esc = html.escape(line)
    if line.startswith("$ "):
        lines.append('<span class="p">$</span> <span class="c">%s</span>' % html.escape(line[2:]))
    elif line.startswith("added ") or line.startswith("resolved ") or line.startswith("installed ") or line.startswith("wrote "):
        lines.append('<span class="g">%s</span>' % esc)
    elif line.startswith("sha256:") or line.startswith("packed "):
        lines.append('<span class="d">%s</span>' % esc)
    elif line.startswith("ok ") or line.startswith("#"):
        lines.append('<span class="g">%s</span>' % esc)
    else:
        lines.append(esc)
body = "\n".join(lines)
open(sys.argv[2], "w", encoding="utf-8").write(f"""<!doctype html>
<html><head><meta charset="utf-8"><style>
body {{ margin: 0; background: #0d1117; }}
.bar {{ background: #161b22; height: 30px; padding: 8px 16px 0; color: #8b949e; font: 13px Menlo, monospace; }}
.dot {{ display: inline-block; width: 11px; height: 11px; border-radius: 50%; margin-right: 6px; }}
pre.term {{ background: #0d1117; color: #d6deeb; font: 15px/1.5 Menlo, "DejaVu Sans Mono", monospace;
         padding: 20px 26px; margin: 0; width: 1468px; white-space: pre-wrap; word-wrap: break-word; }}
.p {{ color: #7ee787; font-weight: bold; }} .c {{ color: #e6edf3; font-weight: bold; }}
.g {{ color: #7ee787; }} .r {{ color: #ff7b72; }} .d {{ color: #79c0ff; }}
</style></head><body>
<div class="bar"><span class="dot" style="background:#ff5f57"></span><span class="dot" style="background:#febc2e"></span><span class="dot" style="background:#28c840"></span> &nbsp;cpm — package manager session</div>
<pre class="term">{body}</pre>
</body></html>""")
PY

wkhtmltoimage --quiet --width 1520 --quality 92 "$TMP/session.html" "$OUT"
echo "wrote $OUT"
