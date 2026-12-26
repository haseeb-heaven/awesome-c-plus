#!/usr/bin/env bash
# Rebuild the docs screenshots for cflex from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
CFLEX="$ROOT/apps/cflex/bin/cflex"
OUT="$ROOT/docs/screenshots/cflex"
TMP="$(mktemp -d /tmp/cflex-shots.XXXXXX)"
mkdir -p "$OUT"
cp "$ROOT/apps/cflex/examples/tokens.hp" "$TMP/tokens.hp"
CPLUS="${CPLUS:-$HOME/.capy/work/cplus-sdk/bin/c+}"

{
  echo "\$ cflex --version && cflex --selftest | tail -2"
  "$CFLEX" --version
  "$CFLEX" --selftest | tail -2
  echo
  echo "\$ cflex examples/tokens.l -o tokens_lexer.cp --header tokens_lexer.hp --stats"
  (cd "$TMP" && "$CFLEX" "$ROOT/apps/cflex/examples/tokens.l" -o tokens_lexer.cp \
      --header tokens_lexer.hp --stats)
  echo
  echo "\$ cflex --check --dump-dfa examples/tokens.l | head -22"
  "$CFLEX" --check --quiet --dump-dfa "$ROOT/apps/cflex/examples/tokens.l" | head -22
  echo "  ..."
} > "$TMP/s1.txt"
(cd "$TMP" && "$CPLUS" build tokens_lexer.cp --release --default --no-werror --sanitize=none -o tokens_lexer >/dev/null 2>&1) || true
"$SHOT" "$OUT/session.png" "cflex — selftest, stats and minimized DFA for tokens.l" < "$TMP/s1.txt"

{
  echo "\$ printf 'if (x1 == 42) /* c */ while (y) { x1 + 1; }' | ./tokens_lexer   # generated lexer"
  printf 'if (x1 == 42) /* c */ while (y) { x1 + 1; }' | (cd "$TMP" && ./tokens_lexer)
  echo
  echo "\$ cflex --check --stats bench spec.l | head -12"
  "$CFLEX" --check --quiet --stats "$ROOT/apps/cflex/examples/wc.l" | head -12
  echo
  echo "\$ cflex --check --stats bench spec.l   # 160-rule benchmark spec"
  python3 - "$ROOT" "$TMP" <<'PY'
import subprocess, sys
root, tmp = sys.argv[1], sys.argv[2]
sys.path.insert(0, root + "/benchmarks/cflex")
import bench
open(tmp + "/big.l", "w").write(bench.make_big_spec())
p = subprocess.run([root + "/apps/cflex/bin/cflex", "--check", "--quiet", "--stats", tmp + "/big.l"],
                   capture_output=True, text=True)
print(p.stdout.strip())
PY
} > "$TMP/s2.txt"
"$SHOT" "$OUT/generated-lexer.png" "cflex — generated lexer run and 160-rule benchmark spec stats" < "$TMP/s2.txt"
rm -rf "$TMP"
echo "wrote $OUT/session.png $OUT/generated-lexer.png"
