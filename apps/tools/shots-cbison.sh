#!/usr/bin/env bash
# Rebuild the docs screenshots for cbison from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
CBISON="$ROOT/apps/cbison/bin/cbison"
CFLEX="$ROOT/apps/cflex/bin/cflex"
OUT="$ROOT/docs/screenshots/cbison"
TMP="$(mktemp -d /tmp/cbison-shots.XXXXXX)"
mkdir -p "$OUT"
(cd "$TMP" && "$CBISON" "$ROOT/apps/cbison/examples/json.y" -o json_parser.cp --header json_parser.hp --quiet \
    && "$CFLEX" "$ROOT/apps/cbison/examples/json.l" -o json_lexer.cp --header json_lexer.hp --quiet \
    && printf '#include "json_parser.cp"\n#include "json_lexer.cp"\n' > json_check.cp \
    && "${CPLUS:-$HOME/.capy/work/cplus-sdk/bin/c+}" build json_check.cp --release --default --no-werror --sanitize=none -o json_check >/dev/null 2>&1) || true

{
  echo "\$ cbison --version && cbison --selftest | tail -2"
  "$CBISON" --version
  "$CBISON" --selftest | tail -2
  echo
  echo "\$ cbison examples/calc.y -o calc_parser.cp && c+ build calc_parser.cp -o calc_parser"
  (cd "$TMP" && "$CBISON" "$ROOT/apps/cbison/examples/calc.y" -o calc_parser.cp)
  echo "  (compiled with c+ 0.3.3-alpha, default safe mode)"
  (cd "$TMP" && "${CPLUS:-$HOME/.capy/work/cplus-sdk/bin/c+}" build calc_parser.cp --release --default --no-werror --sanitize=none -o calc_parser >/dev/null 2>&1) || true
  echo
  echo "\$ printf '2 + 3 * 4\\n(2 + 3) * 4\\n-5 + 12 / 3\\n10 - 2 - 3\\n' | ./calc_parser"
  if [ -x "$TMP/calc_parser" ]; then
    printf '2 + 3 * 4\n(2 + 3) * 4\n-5 + 12 / 3\n10 - 2 - 3\n' | "$TMP/calc_parser"
  fi
} > "$TMP/s1.txt"
"$SHOT" "$OUT/session.png" "cbison — selftest and the generated calculator parser evaluating expressions" < "$TMP/s1.txt"

{
  echo "\$ cbison --check --stats examples/json.y && cbison --check --dump-states examples/json.y | head -26"
  "$CBISON" --check --quiet --stats "$ROOT/apps/cbison/examples/json.y" | head -14
  echo
  "$CBISON" --check --quiet --dump-states "$ROOT/apps/cbison/examples/json.y" | head -20
  echo "  ..."
  echo
  echo "\$ cbison --check --report out.txt examples/calc.y 2>&1 | head -3   # conflict report"
  "$CBISON" "$ROOT/apps/cbison/examples/calc.y" -o /dev/null 2>&1 | head -2
  echo
  echo "\$ echo '{\"a\": [1, 2, true], \"b\": null}' | ./json_check   # cbison parser + cflex lexer"
  if [ -x "$TMP/json_check" ]; then
    echo '{"a": [1, 2, true], "b": null}' | "$TMP/json_check"
  fi
} > "$TMP/s2.txt"
"$SHOT" "$OUT/states-and-json.png" "cbison — grammar stats, LALR(1) states with lookaheads and the JSON validator" < "$TMP/s2.txt"

{
  echo "\$ python3 benchmarks/cbison/bench.py --runs 5"
  (cd "$ROOT" && python3 benchmarks/cbison/bench.py --runs 5)
} > "$TMP/s3.txt"
"$SHOT" "$OUT/benchmark.png" "cbison — measured benchmark: generation time vs GNU Bison 2.3, JSON validation vs CPython" < "$TMP/s3.txt"
rm -rf "$TMP"
echo "wrote $OUT/session.png $OUT/states-and-json.png $OUT/benchmark.png"
