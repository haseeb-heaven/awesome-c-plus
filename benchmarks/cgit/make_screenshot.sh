#!/usr/bin/env bash
# Regenerates docs/screenshots/cgit/session.png from a real cgit session.
# Requires wkhtmltoimage (used only for rendering the captured terminal text).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/docs/screenshots/cgit/session.png"
[ -x "$ROOT/apps/cgit/bin/cgit" ] || bash "$ROOT/apps/cgit/build.sh" >/dev/null
mkdir -p "$ROOT/docs/screenshots/cgit"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cd "$TMP"
export PATH="$ROOT/apps/cgit/bin:$PATH"
LOG="$TMP/session.txt"
: > "$LOG"
run() {
  echo "\$ $*" >> "$LOG"
  eval "$*" >> "$LOG" 2>&1 || true
}

export GIT_AUTHOR_NAME="Haseeb Mir" GIT_AUTHOR_EMAIL="haseeb@example.com"
export GIT_COMMITTER_NAME="Haseeb Mir" GIT_COMMITTER_EMAIL="haseeb@example.com"

run "cgit init demo"
run "cd demo"
run "mkdir -p src"
run "printf '# demo\\nfn main() { print(\"hello cgit\") }\\n' > hello.cp"
run "printf 'fn add(a, b) { return a + b }\\n' > src/math.cp"
run "cgit add ."
run "cgit status --short"
run "cgit commit -m 'initial commit'"
run "cgit checkout -b feature"
run "printf 'fn sub(a, b) { return a - b }\\n' >> src/math.cp"
run "cgit add src/math.cp && cgit commit -m 'add sub helper'"
run "cgit checkout main"
run "printf 'fn version() { return \"0.1.0\" }\\n' >> hello.cp"
run "cgit add . && cgit commit -m 'add version helper'"
run "cgit merge feature"
run "cgit log --oneline"
run "cgit diff HEAD~1 HEAD --stat"
run "cgit branch -v"
run "cgit tag -a v0.1.0 -m 'first release'"
run "cgit cat-file -t v0.1.0"
run "git fsck --full && echo 'git fsck: clean'"
run "cgit status"

python3 - "$LOG" "$TMP/session.html" <<'PY'
import html, sys
text = open(sys.argv[1], encoding="utf-8").read()
lines = []
for line in text.rstrip("\n").splitlines():
    esc = html.escape(line)
    if line.startswith("$ "):
        lines.append('<span class="p">$</span> <span class="c">%s</span>' % html.escape(line[2:]))
    elif line.startswith("diff ") or line.startswith("--- ") or line.startswith("+++ ") or line.startswith("@@"):
        lines.append('<span class="d">%s</span>' % esc)
    elif line.startswith("+") or line.startswith("A "):
        lines.append('<span class="g">%s</span>' % esc)
    elif line.startswith("-") or line.startswith("D "):
        lines.append('<span class="r">%s</span>' % esc)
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
<div class="bar"><span class="dot" style="background:#ff5f57"></span><span class="dot" style="background:#febc2e"></span><span class="dot" style="background:#28c840"></span> &nbsp;cgit — demo session</div>
<pre class="term">{body}</pre>
</body></html>""")
PY

wkhtmltoimage --quiet --width 1520 --quality 92 "$TMP/session.html" "$OUT"
echo "wrote $OUT"
