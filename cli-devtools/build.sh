#!/bin/sh
# Build all six C+ CLI ports into build (override with CLI_BIN_DIR).
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CPLUS=${CPLUS_BIN:-"$ROOT/build/c+"}
OUT=${CLI_BIN_DIR:-"$ROOT/build"}
if [ ! -x "$CPLUS" ]; then
    echo "build.sh: C+ compiler not found at $CPLUS (build it first: cmake --build build --target c+ --parallel 2)" >&2
    exit 1
fi
mkdir -p "$OUT"
FLAGS="--release --default --no-werror --sanitize=none"
# shellcheck disable=SC2086
nice -n 10 "$CPLUS" "$ROOT/cawk/cawk.cp" $FLAGS -I"$ROOT" -l m -o "$OUT/cawk-rel"
# shellcheck disable=SC2086
nice -n 10 "$CPLUS" "$ROOT/cjq/cjq.cp" $FLAGS -I"$ROOT" -l m -o "$OUT/cjq-rel"
# shellcheck disable=SC2086
nice -n 10 "$CPLUS" "$ROOT/ctools/ctools.cp" $FLAGS \
    -I"$ROOT" -I"$ROOT/ctools" -o "$OUT/ctools-rel"
for tool in cgrep cfd cdu; do
    # shellcheck disable=SC2086
    nice -n 10 "$CPLUS" "$ROOT/$tool/$tool.cp" $FLAGS -I"$ROOT" -o "$OUT/$tool"
done
echo "CLI_TOOLS built $OUT/{cawk-rel,cjq-rel,ctools-rel,cgrep,cfd,cdu}"
