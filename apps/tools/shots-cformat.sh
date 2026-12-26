#!/usr/bin/env bash
# Rebuild the docs screenshot for cformat from a real session.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
C="$ROOT/apps/cformat/bin/cformat"
if [ ! -x "$C" ]; then
  bash "$ROOT/apps/cformat/build.sh" >/dev/null
fi
OUT="$ROOT/docs/screenshots/cformat"
mkdir -p "$OUT"
W="$ROOT/.cformat-shot"
rm -rf "$W"
mkdir -p "$W"

cat > "$W/messy.cp" <<'EOF'
int main(void){int total=0;for(int i=0;i<5;i++){total+=i;}if(total>5){printf("total=%d\n",total);}else{puts("small");}return 0;}
EOF

{
  echo "\$ cformat --version"
  "$C" --version
  echo
  echo "\$ cformat --diff messy.cp"
  "$C" --diff "$W/messy.cp" || true
  echo
  echo "\$ cformat -i messy.cp && cat messy.cp"
  "$C" -i "$W/messy.cp"
  cat "$W/messy.cp"
  echo
  echo "\$ cformat --check messy.cp; echo exit=\$?"
  "$C" --check "$W/messy.cp"
  echo "exit=$?"
  echo
  echo "\$ cformat --selftest | tail -3"
  "$C" --selftest | tail -3
  echo
  echo "\$ python3 benchmarks/cformat/bench.py | head -4"
  (cd "$ROOT" && python3 benchmarks/cformat/bench.py | head -4)
} > /tmp/cformat_shot.txt 2>&1

"$SHOT" "$OUT/session.png" "cformat — token-based C+ source formatter: diff, in-place, --check, selftest, benchmark" < /tmp/cformat_shot.txt
rm -rf "$W"
echo "wrote $OUT/session.png"
