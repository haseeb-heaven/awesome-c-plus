#!/bin/sh
# Independent functional audit suite for the C+ cgrep port.
# Usage: BIN_DIR=build sh tests/audit/cgrep_audit.sh
set -u
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BIN=${BIN_DIR:-"$ROOT/build"}
BG="$BIN/cgrep"
WORK=${AUDIT_WORK:-"$ROOT/build/audit"}
pass=0
fail=0

ok() { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); echo "FAIL $1: $2" >&2; }

check_text() {
    name=$1; want_rc=$2; want=$3; shift 3
    "$@" >"$WORK/out" 2>"$WORK/err"
    rc=$?
    got=$(cat "$WORK/out")
    if [ "$rc" -ne "$want_rc" ]; then
        bad "$name" "exit $rc, want $want_rc ($(cat "$WORK/err"))"
    elif [ "$got" != "$want" ]; then
        bad "$name" "stdout differs: $(printf '%s' "$got" | head -c 200)"
    else
        ok
    fi
}

if [ ! -x "$BG" ]; then
    echo "cgrep_audit: $BG missing" >&2
    exit 2
fi
rm -rf "$WORK"
mkdir -p "$WORK/fx"
F="$WORK/fx"
printf '1\n2\nmatch\n3\nmatch\n4\n5\n' > "$F/ctx.txt"
printf 'one\ntwo\ncaf\303\251\n' > "$F/plain.txt"
printf 'Alpha\n' > "$F/case.txt"
ln -s plain.txt "$F/link.txt"

# Overlapping -C context must print each line once, as grep and Blood do.
check_text "context overlap" 0 "1:1
2:2
3-match
4:3
5-match
6:4
7:5" "$BG" -n -C 1 -e '^[0-9]$' "$F/ctx.txt"

# -m 0 selects nothing (matches rg and Blood; GNU grep prints but exits 1).
check_text "max-count 0" 1 "" "$BG" -m 0 one "$F/plain.txt"
check_text "max-count 1" 0 "one" "$BG" -m 1 -e one "$F/plain.txt"

# Explicit symlink operands are followed like grep/rg (Blood does too).
check_text "symlink operand" 0 "one" "$BG" -e one "$F/link.txt"
check_text "symlink operand no match" 1 "" "$BG" zzz "$F/link.txt"

# Literal fast path handles non-ASCII bytes and later occurrences.
check_text "unicode literal" 0 "café" "$BG" -F 'é' "$F/plain.txt"
check_text "literal second occurrence" 0 "two" "$BG" -F two "$F/plain.txt"

# Attached short-option values (-C1, -m1) are accepted like grep and Blood.
check_text "attached -C1" 0 "1:1
2:2
3-match
4:3
5-match
6:4
7:5" "$BG" -n -C1 -e '^[0-9]$' "$F/ctx.txt"
check_text "attached -m1" 0 "one" "$BG" -m1 -e one "$F/plain.txt"

echo "BGREP_AUDIT $pass passed $fail failed"
[ "$fail" -eq 0 ]
