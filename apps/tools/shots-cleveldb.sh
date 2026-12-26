#!/usr/bin/env bash
# Rebuild the cleveldb screenshots from real CLI sessions.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/apps/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
C="$ROOT/apps/cleveldb/bin/cleveldb"
OUT="$ROOT/docs/screenshots/cleveldb"
mkdir -p "$OUT"
W="$ROOT/.cveldb-shot"
rm -rf "$W"; mkdir -p "$W"
DB="$W/demo.db"

{
  echo "\$ cleveldb init demo.db"
  "$C" init "$DB"
  echo "\$ cleveldb put demo.db greeting \"hello from cleveldb\""
  "$C" put "$DB" greeting "hello from cleveldb"
  echo "\$ cleveldb put demo.db lang cplus && cleveldb put demo.db engine lsm"
  "$C" put "$DB" lang cplus
  "$C" put "$DB" engine lsm
  echo "\$ cleveldb get demo.db greeting"
  "$C" get "$DB" greeting
  echo "\$ printf 'put user:1 ada\\nput user:2 grace\\nput user:3 alan\\ndel user:2\\n' | cleveldb batch demo.db -"
  printf 'put user:1 ada\nput user:2 grace\nput user:3 alan\ndel user:2\n' | "$C" batch "$DB" -
  echo "\$ cleveldb scan demo.db --keys-only"
  "$C" scan "$DB" --keys-only
  echo "\$ cleveldb compact demo.db --verbose && cleveldb stats demo.db"
  "$C" compact "$DB" --verbose
  "$C" stats "$DB"
  echo "\$ cleveldb verify demo.db"
  "$C" verify "$DB"
} > "$W/session.txt" 2>&1
"$SHOT" "$OUT/session.png" "cleveldb — LSM ordered key-value database in Modern C+: put, batch, scan, compact, verify" < "$W/session.txt"

{
  echo "\$ cleveldb bench bench.db --entries 50000 --value-size 100 --gets 20000"
  "$C" bench "$W/bench.db" --entries 50000 --value-size 100 --gets 20000
  echo
  echo "\$ printf 'put a 1\\nput b 2\\nsnapshot\\nput a 99\\nget a --snapshot=2\\nget a\\n' | cleveldb session snap.db"
  "$C" init "$W/snap.db" >/dev/null
  printf 'put a 1\nput b 2\nsnapshot\nput a 99\nget a --snapshot=2\nget a\n' | "$C" session "$W/snap.db"
} > "$W/bench.txt" 2>&1
"$SHOT" "$OUT/bench.png" "cleveldb — in-process benchmark and snapshot isolation" < "$W/bench.txt"
rm -rf "$W"
echo "wrote $OUT/session.png $OUT/bench.png"
