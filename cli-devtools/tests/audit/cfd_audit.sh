#!/bin/sh
# Independent functional audit suite for the C+ cfd port.
# Usage: BIN_DIR=build sh tests/audit/cfd_audit.sh
set -u
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BIN=${BIN_DIR:-"$ROOT/build"}
BF="$BIN/cfd"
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

if [ ! -x "$BF" ]; then
    echo "cfd_audit: $BF missing" >&2
    exit 2
fi
rm -rf "$WORK"
mkdir -p "$WORK/fx/sub"
F="$WORK/fx"
printf 'hello\n' > "$F/a.txt"
printf 'hello\n' > "$F/a.md"
dd if=/dev/zero of="$F/big.txt" bs=1 count=2000 2>/dev/null
printf 'inside\n' > "$F/sub/inside.txt"
ln -s sub "$F/dirlink"

# Filters must also apply to explicit file operands.
check_text "explicit file ext mismatch" 0 "" "$BF" -e txt a.md "$F/a.md"
check_text "explicit file ext match" 0 "$F/a.md" "$BF" -e md a.md "$F/a.md"
check_text "explicit file size filter" 0 "" "$BF" -S +1000 a.txt "$F/a.txt"
check_text "explicit file type filter" 0 "" "$BF" -t d a.txt "$F/a.txt"
check_text "explicit file exclude" 0 "" "$BF" -E a.txt a.txt "$F/a.txt"

# -L follows a symlinked root directory.
check_text "follow root symlink dir" 0 "$F/dirlink/inside.txt" "$BF" -L inside "$F/dirlink"

# Absolute path still resolves when realpath fails on a dangling symlink.
ln -s /nonexistent/target "$F/broken"
check_text "absolute broken symlink" 0 "$F/broken" sh -c 'cd "$1" && "$2" -a broken .' _ "$F" "$BF"

# Attached short-option values (-d1, -etxt) are accepted.
check_text "attached -d1" 0 "$F/a.txt" "$BF" -d1 --exact a.txt "$F"
check_text "attached -etxt" 0 "$F/a.txt" "$BF" -etxt --exact a.txt "$F"

# Malformed size and time specs are rejected with exit 2.
check_text "reject malformed size" 2 "" "$BF" -S 5x a "$F"
check_text "reject negative when" 2 "" "$BF" --changed-within -1d a "$F"
check_text "reject overflow when" 2 "" "$BF" --changed-within 99999999999999999999y a "$F"

# Trees deeper than 64 levels must not be silently truncated.
p="$F/deep"
mkdir -p "$p"
i=0
while [ "$i" -lt 75 ]; do p="$p/d"; mkdir "$p"; i=$((i + 1)); done
printf 'leaf\n' > "$p/leaf.txt"
check_text "deep tree beyond 64" 0 "$p/leaf.txt" "$BF" --exact leaf.txt "$F/deep"
ln -s ../.. "$p/up"
check_text "follow loop terminates" 0 "$p/leaf.txt" "$BF" -L --exact leaf.txt "$F/deep"

echo "BFD_AUDIT $pass passed $fail failed"
[ "$fail" -eq 0 ]
