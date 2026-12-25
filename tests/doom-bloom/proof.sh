#!/bin/sh
# Deterministic end-to-end proof for the C+ DOOM port.
# Requires the shareware doom1.wad v1.9 beside this script or via DOOM_WAD.
# Prints DOOM_CPLUS_TEST FAIL ... on failure and a final DOOM_CPLUS_TEST
# line, or DOOM_CPLUS_TEST SKIP when the WAD is absent.
set -u
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$DIR/../.." && pwd)
BIN=${DOOM_BIN:-"$ROOT/games-3d/doom-bloom/bin/doom-bloom"}
OUT=${DOOM_PROOF_OUT:-"$(mktemp -d "${TMPDIR:-/tmp}/doom-bloom-proof.XXXXXX")"}
WAD=${DOOM_WAD:-""}
if [ -z "$WAD" ]; then
    for cand in "$DIR/doom1.wad" "$ROOT/doom1.wad" "$ROOT/games-3d/doom-bloom/doom1.wad"; do
        if [ -f "$cand" ]; then WAD="$cand"; break; fi
    done
fi
if [ -z "$WAD" ] || [ ! -f "$WAD" ]; then
    echo "DOOM_CPLUS_TEST SKIP doom1.wad absent (shareware v1.9, MD5 f0cefca49926d00903cf57551d901abe)"
    exit 0
fi
if [ ! -x "$BIN" ]; then
    sh "$ROOT/games-3d/doom-bloom/build.sh" || { echo "DOOM_CPLUS_TEST FAIL build"; exit 1; }
fi
[ -x "$BIN" ] || { echo "DOOM_CPLUS_TEST FAIL missing binary $BIN"; exit 1; }

want=f0cefca49926d00903cf57551d901abe
if command -v md5 >/dev/null 2>&1; then got=$(md5 -q "$WAD"); else got=$(md5sum "$WAD" | awk '{print $1}'); fi
if [ "$got" != "$want" ]; then
    echo "DOOM_CPLUS_TEST FAIL wad-md5 got=$got want=$want"
    exit 1
fi

mkdir -p "$OUT"
rm -f "$OUT/shot.ppm" "$OUT/proof.log"
DOOM_WAD="$WAD" "$BIN" --proof --steps 1000 --shot "$OUT/shot.ppm" > "$OUT/proof.log" 2>&1
rc=$?
LINE=$(tail -1 "$OUT/proof.log")

cases=0; pass=0; fail=0
check() { cases=$((cases + 1)); if [ "$1" = ok ]; then pass=$((pass + 1)); else fail=$((fail + 1)); echo "DOOM_CPLUS_TEST FAIL $2"; fi; }

[ "$rc" -eq 0 ] && check ok run || check no run
echo "$LINE" | grep -q 'DOOM_CPLUS proof .*map=1 mode=2' && check ok map || check no map
echo "$LINE" | grep -Eq 'kills=[1-9][0-9]*/[0-9]+' && check ok combat || check no combat
echo "$LINE" | grep -Eq 'audio_peak=0\.[0-9]*[1-9]' && check ok audio || check no audio
if [ -s "$OUT/shot.ppm" ] && [ "$(head -c 2 "$OUT/shot.ppm")" = "P6" ]; then check ok screenshot; else check no screenshot; fi

for lv in 2 3 4 5 6 7 8 9; do
    doout=$(DOOM_WAD="$WAD" "$BIN" --proof --level "$lv" --steps 300 2>&1 | tail -1)
    echo "$doout" | grep -q "map=$lv mode=2" && check ok "level-$lv" || { check no "level-$lv"; echo "  got: $doout"; }
done

[ -s "$ROOT/docs/screenshots/doom-bloom/doom.png" ] && check ok committed-screenshot || check no committed-screenshot
[ -s "$ROOT/docs/screenshots/doom-bloom/gameplay.gif" ] && [ "$(head -c 3 "$ROOT/docs/screenshots/doom-bloom/gameplay.gif")" = "GIF" ] && check ok committed-gif || check no committed-gif

echo "$LINE"
echo "DOOM_CPLUS_TEST cases=$cases pass=$pass fail=$fail"
[ "$fail" -eq 0 ]
