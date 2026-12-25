#!/usr/bin/env bash
# Rebuild the docs screenshots for python-parser from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/compilers-infra/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
P="$ROOT/compilers-infra/python-parser/bin/python-parser"
C="$ROOT/tests/python-parser/corpus"
OUT="$ROOT/docs/screenshots/python-parser"
mkdir -p "$OUT"

{
  echo "\$ python-parser --stats tests/python-parser/corpus/sample_1000.py"
  "$P" --stats "$C/sample_1000.py"
  echo
  echo "\$ python-parser --sexp tests/python-parser/corpus/basics.py | head -c 520"
  "$P" --sexp "$C/basics.py" | head -c 520 | fold -w 140; echo " ..."
  echo
  echo "\$ python-parser -e 'total = a * (b + 1)'"
  "$P" -e 'total = a * (b + 1)' | fold -w 140
  echo
  echo "\$ python-parser tests/python-parser/corpus/errors/bad_syntax.py"
  "$P" "$C/errors/bad_syntax.py" || true
} > /tmp/pp1.txt
"$SHOT" "$OUT/ast-output.png" "python-parser — AST output (JSON, S-expression, error with line:col)" < /tmp/pp1.txt

{
  echo "\$ python-parser --tokens tests/python-parser/corpus/basics.py | head -14"
  "$P" --tokens "$C/basics.py" | head -14
  echo "  ..."
  echo
  echo "\$ python-parser --bench 200 tests/python-parser/corpus/sample_1000.py"
  "$P" --bench 200 "$C/sample_1000.py"
  echo
  echo "\$ python3 benchmarks/python-parser/bench.py --runs 15 | tail -12"
  (cd "$ROOT" && python3 benchmarks/python-parser/bench.py --runs 15 | tail -12) | fold -w 140
} > /tmp/pp2.txt
"$SHOT" "$OUT/tokens-and-bench.png" "python-parser — lexer tokens, --bench and CPython ast.parse comparison" < /tmp/pp2.txt
echo "wrote $OUT/ast-output.png $OUT/tokens-and-bench.png"
