#!/usr/bin/env bash
# Rebuild the docs screenshots for rivet-actors from a real run.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/compilers-infra/tools"
SHOT="$HERE/termshot"
if [ ! -x "$SHOT" ] || [ "$HERE/termshot.m" -nt "$SHOT" ]; then
  clang -fobjc-arc -O2 -o "$SHOT" "$HERE/termshot.m" \
    -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework CoreText -framework ImageIO -framework UniformTypeIdentifiers
fi
R="$ROOT/compilers-infra/rivet-actors/bin/rivet-actors"
S="$ROOT/compilers-infra/rivet-actors/examples/counter.rvt"
OUT="$ROOT/docs/screenshots/rivet-actors"
mkdir -p "$OUT"
W="$ROOT/.rivet-shot"
rm -rf "$W"; mkdir -p "$W"
PORT=7931

{
  echo "\$ rivet-actors check examples/counter.rvt"
  "$R" check "$S"
  echo
  echo "\$ rivet-actors run examples/counter.rvt --port $PORT --data $W/data &"
  "$R" run "$S" --port $PORT --data "$W/data" > "$W/server.log" 2>&1 &
  SPID=$!
  trap 'kill $SPID 2>/dev/null || true' EXIT
  sleep 0.4
  echo "\$ rivet-actors send $PORT counter inc"
  "$R" send $PORT counter inc
  echo "\$ rivet-actors send $PORT counter add 10"
  "$R" send $PORT counter add 10
  echo "\$ rivet-actors send $PORT counter rename \"main counter\""
  "$R" send $PORT counter rename "main counter"
  echo "\$ rivet-actors get $PORT counter"
  "$R" get $PORT counter
  echo "\$ rivet-actors spawn $PORT gauge gauge-2"
  "$R" spawn $PORT gauge gauge-2
  echo "\$ rivet-actors send $PORT gauge-2 set 99   # \$arg substitution"
  "$R" send $PORT gauge-2 set 99
  echo "\$ rivet-actors list $PORT"
  "$R" list $PORT
  echo "\$ rivet-actors stats $PORT"
  "$R" stats $PORT
  echo "\$ rivet-actors stop $PORT"
  "$R" stop $PORT
  wait $SPID || true
  echo
  echo "\$ cat server.log"
  cat "$W/server.log"
  echo "\$ cat data/counter.jsonl   # append-only state log"
  cat "$W/data/counter.jsonl"
} > /tmp/rivet_shot1.txt 2>&1
fold -w 150 /tmp/rivet_shot1.txt > /tmp/rivet_shot1f.txt
"$SHOT" "$OUT/session.png" "rivet-actors — durable actor runtime: RPC, timers, append-only state log" < /tmp/rivet_shot1f.txt

{
  echo "\$ # restart the runtime on the same data dir: state is replayed from the log"
  "$R" run "$S" --port $PORT --data "$W/data" > "$W/server2.log" 2>&1 &
  SPID=$!
  sleep 0.4
  echo "\$ rivet-actors get $PORT counter          # after restart"
  "$R" get $PORT counter
  echo "\$ rivet-actors get $PORT gauge-2"
  "$R" get $PORT gauge-2
  echo "\$ rivet-actors stop $PORT"
  "$R" stop $PORT
  wait $SPID || true
  echo
  echo "\$ python3 benchmarks/rivet-actors/bench.py"
  (cd "$ROOT" && python3 benchmarks/rivet-actors/bench.py)
} > /tmp/rivet_shot2.txt 2>&1
fold -w 150 /tmp/rivet_shot2.txt > /tmp/rivet_shot2f.txt
"$SHOT" "$OUT/restart-and-bench.png" "rivet-actors — persistence across restart and benchmark" < /tmp/rivet_shot2f.txt
rm -rf "$W"
echo "wrote $OUT/session.png $OUT/restart-and-bench.png"
