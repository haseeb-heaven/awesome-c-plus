#!/usr/bin/env bash
# Rebuild the docs screenshots for cpython from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
P="$ROOT/apps/cpython/bin/cpython"
C="$ROOT/tests/cpython/corpus"
OUT="$ROOT/docs/screenshots/cpython"
mkdir -p "$OUT"

{
  echo "\$ cpython --stats tests/cpython/corpus/sample_1000.py"
  "$P" --stats "$C/sample_1000.py"
  echo
  echo "\$ cpython --sexp tests/cpython/corpus/basics.py | head -c 520"
  "$P" --sexp "$C/basics.py" | head -c 520 | fold -w 140; echo " ..."
  echo
  echo "\$ cpython -e 'total = a * (b + 1)'"
  "$P" -e 'total = a * (b + 1)' | fold -w 140
  echo
  echo "\$ cpython tests/cpython/corpus/errors/bad_syntax.py"
  "$P" "$C/errors/bad_syntax.py" || true
} > /tmp/pp1.txt
"$SHOT" "$OUT/ast-output.png" "cpython — AST output (JSON, S-expression, error with line:col)" < /tmp/pp1.txt

{
  echo "\$ cpython --tokens tests/cpython/corpus/basics.py | head -14"
  "$P" --tokens "$C/basics.py" | head -14
  echo "  ..."
  echo
  echo "\$ cpython --bench 200 tests/cpython/corpus/sample_1000.py"
  "$P" --bench 200 "$C/sample_1000.py"
  echo
  echo "\$ python3 benchmarks/cpython/bench.py --runs 15 | tail -12"
  (cd "$ROOT" && python3 benchmarks/cpython/bench.py --runs 15 | tail -12) | fold -w 140
} > /tmp/pp2.txt
"$SHOT" "$OUT/tokens-and-bench.png" "cpython — lexer tokens, --bench and CPython ast.parse comparison" < /tmp/pp2.txt
echo "wrote $OUT/ast-output.png $OUT/tokens-and-bench.png"
