#!/usr/bin/env bash
# Rebuild the docs screenshots for stillroom-backend from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/compilers-infra/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
S="$ROOT/compilers-infra/stillroom-backend/bin/stillroom"
OUT="$ROOT/docs/screenshots/stillroom-backend"
mkdir -p "$OUT"
PORT=8211
"$S" $PORT > /tmp/stillroom-shot.log 2>&1 &
SPID=$!
trap 'kill $SPID 2>/dev/null || true' EXIT
sleep 0.3

{
  echo "\$ stillroom $PORT &"
  cat /tmp/stillroom-shot.log
  echo
  echo "\$ curl -s localhost:$PORT/health"
  curl -s localhost:$PORT/health; echo
  echo "\$ curl -s -X POST -d '{\"name\":\"widget\",\"value\":42}' localhost:$PORT/api/items"
  curl -s -X POST -d '{"name":"widget","value":42}' localhost:$PORT/api/items; echo
  echo "\$ curl -s -X POST -d '{\"name\":\"gadget\"}' localhost:$PORT/api/items"
  curl -s -X POST -d '{"name":"gadget"}' localhost:$PORT/api/items; echo
  echo "\$ curl -s localhost:$PORT/api/items"
  curl -s localhost:$PORT/api/items; echo
  echo "\$ curl -s localhost:$PORT/api/items/1"
  curl -s localhost:$PORT/api/items/1; echo
  echo "\$ curl -s -X DELETE localhost:$PORT/api/items/1"
  curl -s -X DELETE localhost:$PORT/api/items/1; echo
  echo "\$ curl -s -i localhost:$PORT/api/items/99 | head -1"
  curl -s -i localhost:$PORT/api/items/99 | head -1
  echo "\$ curl -s -i -X PUT localhost:$PORT/api/items | head -1"
  curl -s -i -X PUT localhost:$PORT/api/items | head -1
  echo "\$ curl -s 'localhost:$PORT/api/bench?n=1000000'"
  curl -s "localhost:$PORT/api/bench?n=1000000"; echo
  echo "\$ curl -s localhost:$PORT/api/stats"
  curl -s localhost:$PORT/api/stats; echo
  echo "\$ curl -s localhost:$PORT/ | head -c 200"
  curl -s localhost:$PORT/ | head -c 200; echo " ..."
} > /tmp/stillroom_shot1.txt 2>&1
fold -w 150 /tmp/stillroom_shot1.txt > /tmp/stillroom_shot1f.txt
"$SHOT" "$OUT/routes.png" "stillroom — minimal HTTP/1.1 JSON backend: routes, items CRUD, bench, arena stats" < /tmp/stillroom_shot1f.txt

{
  echo "\$ python3 benchmarks/stillroom-backend/bench.py --requests 5000"
  (cd "$ROOT" && python3 benchmarks/stillroom-backend/bench.py --requests 5000)
} > /tmp/stillroom_shot2.txt 2>&1
fold -w 150 /tmp/stillroom_shot2.txt > /tmp/stillroom_shot2f.txt
"$SHOT" "$OUT/benchmark.png" "stillroom — startup time, resident memory and throughput vs a Python HTTP baseline" < /tmp/stillroom_shot2f.txt
kill $SPID 2>/dev/null || true
trap - EXIT
echo "wrote $OUT/routes.png $OUT/benchmark.png"
