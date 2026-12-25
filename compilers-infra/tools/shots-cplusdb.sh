#!/usr/bin/env bash
# Rebuild the docs screenshots for cplusdb from a real session.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/compilers-infra/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
C="$ROOT/compilers-infra/cplusdb/bin/cplusdb"
OUT="$ROOT/docs/screenshots/cplusdb"
mkdir -p "$OUT"
W="$ROOT/.cplusdb-shot"
rm -rf "$W"; mkdir -p "$W"
DB="$W/demo.cdb"

{
  echo "\$ cplusdb demo.cdb init"
  "$C" "$DB" init
  echo "\$ cplusdb demo.cdb set greeting \"hello world\""
  "$C" "$DB" set greeting "hello world"
  echo "\$ cplusdb demo.cdb set config --from-file config.txt   # 3 lines"
  printf 'port=8080\nmode=dev\n' > "$W/config.txt"
  "$C" "$DB" set config --from-file "$W/config.txt"
  echo "\$ cplusdb demo.cdb status"
  "$C" "$DB" status
  echo "\$ cplusdb demo.cdb commit -m \"initial commit\""
  "$C" "$DB" commit -m "initial commit"
  echo "\$ cplusdb demo.cdb branch feature && cplusdb demo.cdb checkout feature"
  "$C" "$DB" branch feature
  "$C" "$DB" checkout feature
  echo "\$ cplusdb demo.cdb set greeting \"hello from feature\" && commit"
  "$C" "$DB" set greeting "hello from feature"
  "$C" "$DB" commit -m "feature greets differently"
  echo "\$ cplusdb demo.cdb checkout main"
  "$C" "$DB" checkout main
  echo "\$ cplusdb demo.cdb set greeting \"hello from main\" && commit"
  "$C" "$DB" set greeting "hello from main"
  "$C" "$DB" commit -m "main greets differently"
  echo "\$ cplusdb demo.cdb merge feature   # 3-way merge with a conflict report"
  "$C" "$DB" merge feature || true
  echo "\$ cplusdb demo.cdb set greeting \"hello everyone\" && commit"
  "$C" "$DB" set greeting "hello everyone"
  "$C" "$DB" commit -m "resolve the greeting"
} > /tmp/cplusdb_shot1.txt 2>&1
"$SHOT" "$OUT/session.png" "cplusdb — single-file Git-style database: commits, branches, 3-way merge conflict" < /tmp/cplusdb_shot1.txt

{
  echo "\$ cplusdb demo.cdb log --oneline"
  "$C" "$DB" log --oneline
  echo
  echo "\$ cplusdb demo.cdb diff HEAD feature~1   # (feature tip vs its parent)"
  F=$("$C" "$DB" log --all --oneline | grep "feature greets" | cut -d' ' -f1)
  "$C" "$DB" diff HEAD "$F" || true
  echo
  echo "\$ cplusdb demo.cdb show HEAD"
  "$C" "$DB" show HEAD
  echo "\$ cplusdb demo.cdb verify && cplusdb demo.cdb stats && cplusdb demo.cdb compact"
  "$C" "$DB" verify
  "$C" "$DB" stats
  "$C" "$DB" compact
  echo
  echo "\$ python3 benchmarks/cplusdb/bench.py | tail -12"
  (cd "$ROOT" && python3 benchmarks/cplusdb/bench.py | tail -12)
} > /tmp/cplusdb_shot2.txt 2>&1
"$SHOT" "$OUT/log-diff-bench.png" "cplusdb — history, diff, verification and benchmark" < /tmp/cplusdb_shot2.txt
rm -rf "$W"
echo "wrote $OUT/session.png $OUT/log-diff-bench.png"
