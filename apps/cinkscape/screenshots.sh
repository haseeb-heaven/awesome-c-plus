#!/usr/bin/env bash
# Regenerate the README screenshots by replaying scripted GUI sessions.
# Usage: ./screenshots.sh   (writes docs/screenshots/cinkscape/*.png)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
BIN="$HERE/bin/cinkscape"
OUT="$ROOT/docs/screenshots/cinkscape"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$OUT"
[ -x "$BIN" ] || "$HERE/build.sh"

# 1. The editor with the logo sample loaded.
"$BIN" gui "$HERE/samples/logo.svg" --screenshot "$OUT/cinkscape-editor.png" --frames 14 >/dev/null

# 2. Node tool on a Bezier path: click the curve, then select its first node
#    so the handles and the selection readout are visible.
cat > "$WORK/node.txt" <<'EOF'
key n
click 231 246
wait 380
click 93 390
shot SHOT_NODE
quit
EOF
sed -i '' "s|SHOT_NODE|$OUT/cinkscape-node-edit.png|" "$WORK/node.txt" 2>/dev/null || \
  sed -i "s|SHOT_NODE|$OUT/cinkscape-node-edit.png|" "$WORK/node.txt"
"$BIN" gui "$HERE/samples/bezier.svg" --script "$WORK/node.txt" >/dev/null

# 3. Bezier pen in progress on a fresh document.
cat > "$WORK/fresh.svg" <<'EOF'
<svg xmlns="http://www.w3.org/2000/svg" width="400" height="300" viewBox="0 0 400 300"></svg>
EOF
cat > "$WORK/pen.txt" <<'EOF'
key b
click 267 327
wait 380
drag 520 200 640 130
wait 380
click 731 411
wait 380
click 436 538
shot SHOT_PEN
quit
EOF
sed -i '' "s|SHOT_PEN|$OUT/cinkscape-bezier-pen.png|" "$WORK/pen.txt" 2>/dev/null || \
  sed -i "s|SHOT_PEN|$OUT/cinkscape-bezier-pen.png|" "$WORK/pen.txt"
"$BIN" gui "$WORK/fresh.svg" --script "$WORK/pen.txt" >/dev/null

ls -l "$OUT"
