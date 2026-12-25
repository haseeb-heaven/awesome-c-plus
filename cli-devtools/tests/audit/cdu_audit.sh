#!/bin/sh
# Independent functional audit suite for the C+ cdu port.
# Usage: BIN_DIR=build sh tests/audit/cdu_audit.sh
set -u
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BIN=${BIN_DIR:-"$ROOT/build"}
BD="$BIN/cdu"
WORK=${AUDIT_WORK:-"$ROOT/build/audit"}
pass=0
fail=0

ok() { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); echo "FAIL $1: $2" >&2; }

check_rc() {
    name=$1; want_rc=$2; shift 2
    "$@" >"$WORK/out" 2>"$WORK/err"
    rc=$?
    if [ "$rc" -ne "$want_rc" ]; then
        bad "$name" "exit $rc, want $want_rc ($(cat "$WORK/err"))"
    else
        ok
    fi
}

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

check_err() {
    name=$1; want_rc=$2; needle=$3; shift 3
    "$@" >"$WORK/out" 2>"$WORK/err"
    rc=$?
    if [ "$rc" -ne "$want_rc" ]; then
        bad "$name" "exit $rc, want $want_rc"
    elif ! grep -F -- "$needle" "$WORK/err" >/dev/null; then
        bad "$name" "stderr missing '$needle'"
    else
        ok
    fi
}

check_contains() {
    name=$1; want_rc=$2; needle=$3; shift 3
    "$@" >"$WORK/out" 2>"$WORK/err"
    rc=$?
    if [ "$rc" -ne "$want_rc" ]; then
        bad "$name" "exit $rc, want $want_rc ($(cat "$WORK/err"))"
    elif ! grep -F -- "$needle" "$WORK/out" >/dev/null; then
        bad "$name" "stdout missing '$needle'"
    else
        ok
    fi
}

if [ ! -x "$BD" ]; then
    echo "cdu_audit: $BD missing" >&2
    exit 2
fi
rm -rf "$WORK"
mkdir -p "$WORK/fx/cache" "$WORK/fx/fakecache" "$WORK/fx/plain"
printf 'data\n' > "$WORK/fx/cache/a.txt"
printf 'Signature: 8a477f597d28d172789f06886806bc55\n' > "$WORK/fx/cache/CACHEDIR.TAG"
printf 'not a cache tag\n' > "$WORK/fx/fakecache/CACHEDIR.TAG"
printf 'keep\n' > "$WORK/fx/fakecache/f.txt"
printf '1234567890' > "$WORK/fx/f.txt"
F="$WORK/fx"

# "--" ends option parsing; a dash-prefixed operand is a path.
(cd "$F" && printf 'x\n' > ./-dashfile)
check_contains "option terminator" 0 "-dashfile" sh -c 'cd "$1" && "$2" -a -s -- -dashfile' _ "$F" "$BD"
check_contains "attached -d1" 0 "$F/f.txt" "$BD" -a --paths-only -d1 "$F"
check_contains "attached -B10" 0 "$F" "$BD" -a -B10 -s "$F"

# Ceiling division must not overflow on a huge block size; signed sizes fail.
want=$(printf '1\t%s' "$F")
check_text "huge block-size no overflow" 0 "$want" "$BD" -B 18446744073709551615 -s "$F"
check_rc "negative block-size" 2 "$BD" -B -1 -s "$F"
check_rc "negative min-bytes" 2 "$BD" --min-bytes -1 -s "$F"

# Failure paths stay quiet on stdout and report the reason on stderr.
check_text "missing root no headings" 1 "" "$BD" /nonexistent/audit-path
mkdir -p "$F/noperm"
printf 'x\n' > "$F/noperm/inside"
chmod 000 "$F/noperm"
check_err "unreadable dir reported" 0 "Permission denied" "$BD" -a "$F/noperm"
chmod 755 "$F/noperm"

# --paths-only and -0 must list an explicit file operand (Blood does).
check_contains "paths-only file operand" 0 "$F/f.txt" "$BD" -a --paths-only "$F/f.txt"
check_text "print0 file operand" 0 "$(printf '%s\0' "$F/f.txt")" "$BD" -0 -a "$F/f.txt"

# JSON must stay syntactically valid when no root exists.
check_rc "json missing root rc" 1 "$BD" --json /nonexistent/audit-path
if ! python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$WORK/out" 2>/dev/null; then
    bad "json missing root valid" "stdout is not valid JSON: $(cat "$WORK/out")"
else
    ok
fi

# --exclude-caches must require the CACHEDIR.TAG signature, not any file.
check_contains "valid cache tag excluded" 0 "fakecache" "$BD" -a --exclude-caches --paths-only "$F"
check_contains "fake cache tag kept" 0 "fakecache/f.txt" "$BD" -a --exclude-caches --paths-only "$F"
if "$BD" -a --exclude-caches --paths-only "$F" | grep -F "$F/cache/" >/dev/null; then
    bad "valid cache contents skipped" "cache contents printed"
else
    ok
fi

# Trees deeper than 64 levels must be counted, and -L loops must terminate.
p="$F/deep"
mkdir -p "$p"
i=0
while [ "$i" -lt 75 ]; do p="$p/d"; mkdir "$p"; i=$((i + 1)); done
printf 'leaf\n' > "$p/leaf.txt"
check_contains "deep tree counted" 0 "leaf.txt" "$BD" -a --paths-only "$F/deep"
ln -s ../.. "$p/up"
check_contains "follow loop terminates" 0 "leaf.txt" "$BD" -L -a --paths-only "$F/deep"

echo "BDU_AUDIT $pass passed $fail failed"
[ "$fail" -eq 0 ]
