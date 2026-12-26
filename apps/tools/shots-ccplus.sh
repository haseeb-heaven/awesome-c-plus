#!/usr/bin/env bash
# Rebuild the docs screenshots for ccplus from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
P="$ROOT/apps/ccplus/bin/ccplus"
C="$ROOT/tests/ccplus/corpus"
N="$ROOT/tests/ccplus/negative"
OUT="$ROOT/docs/screenshots/ccplus"
mkdir -p "$OUT"

{
  echo "\$ ccplus --version"
  "$P" --version
  echo
  echo "\$ ccplus --selftest"
  "$P" --selftest
  echo
  echo "\$ ccplus --stats tests/ccplus/corpus/json_mini.c"
  (cd "$ROOT" && "$P" --stats tests/ccplus/corpus/json_mini.c)
} > /tmp/ccplus1.txt
"$SHOT" "$OUT/selftest.png" "ccplus — self test suite, version and frontend statistics" < /tmp/ccplus1.txt

{
  echo "\$ ccplus tests/ccplus/corpus/ringbuf.c"
  (cd "$ROOT" && "$P" --verbose tests/ccplus/corpus/ringbuf.c)
  echo
  echo "\$ ccplus tests/ccplus/corpus/json_mini.c --emit-json | head -c 640"
  (cd "$ROOT" && "$P" --emit-json tests/ccplus/corpus/json_mini.c 2>/dev/null | head -c 640 | fold -w 132) || true; echo " ..."
  echo
  echo "\$ ccplus --dump-ast tests/ccplus/corpus/ringbuf.c | sed -n '120,142p'"
  (cd "$ROOT" && "$P" --dump-ast tests/ccplus/corpus/ringbuf.c | sed -n '120,142p') || true
} > /tmp/ccplus2.txt
"$SHOT" "$OUT/ast-output.png" "ccplus — JSON AST and type-annotated AST dump" < /tmp/ccplus2.txt

{
  echo "\$ ccplus tests/ccplus/negative/duplicate_case_value.c"
  (cd "$ROOT" && "$P" tests/ccplus/negative/duplicate_case_value.c) || true
  echo
  echo "\$ ccplus tests/ccplus/negative/unknown_member.c"
  (cd "$ROOT" && "$P" tests/ccplus/negative/unknown_member.c) || true
  echo
  echo "\$ ccplus tests/ccplus/negative/incompatible_assignment.c"
  (cd "$ROOT" && "$P" tests/ccplus/negative/incompatible_assignment.c) || true
  echo
  echo "\$ ccplus --symbols tests/ccplus/corpus/ringbuf.c | head -16"
  (cd "$ROOT" && "$P" --symbols tests/ccplus/corpus/ringbuf.c | head -16) || true
} > /tmp/ccplus3.txt
"$SHOT" "$OUT/diagnostics.png" "ccplus — diagnostics with line:col carets and the symbol table" < /tmp/ccplus3.txt

echo "wrote $OUT/selftest.png $OUT/ast-output.png $OUT/diagnostics.png"
