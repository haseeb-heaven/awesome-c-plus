#!/bin/sh
# End-to-end tests for the C+ CLI ports (cgrep, cfd, cdu).
# ONLY=cgrep|cfd|cdu runs just that tool's cases (check names are prefixed).
# Compares real stdout bytes and exit codes on a real fixture tree.
#   CLI_BIN_DIR=<apps>   parent of the app folders (default: <repo>/apps)
set -u
export LC_ALL=C
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BIN_DIR=${CLI_BIN_DIR:-"$ROOT/apps"}
WORK=${CLI_TEST_WORK:-"$ROOT/build/tests/cli-ports-work"}
TMP="$ROOT/build/tests/cli-ports-tmp"
pass=0
fail=0

fail_case() {
    fail=$((fail + 1))
    echo "FAIL $1: $2" >&2
}
pass_case() { pass=$((pass + 1)); }

only_run() {
    [ -z "${ONLY:-}" ] && return 0
    case "$1" in "$ONLY"*) return 0 ;; *) return 1 ;; esac
}

if [ ! -x "$BIN_DIR/cgrep/bin/cgrep" ] || [ ! -x "$BIN_DIR/cfd/bin/cfd" ] || [ ! -x "$BIN_DIR/cdu/bin/cdu" ]; then
    echo "run_cli_tests: binaries missing under $BIN_DIR/<tool>/bin (run apps/<tool>/build.sh)" >&2
    exit 2
fi

rm -rf "$WORK" "$TMP"
mkdir -p "$WORK" "$TMP"
cp -R "$ROOT/tests/cli-ports/fixtures/tree/." "$WORK/"
cd "$WORK" || exit 2

printf 'ignored\n' > ignored.txt
printf 'alpha\0binary\n' > binary.dat
ln -s alpha.txt link.txt
printf 'hardlink\n' > hard1.txt
ln hard1.txt hard2.txt
printf '#!/bin/sh\necho hi\n' > script.sh
chmod +x script.sh
mkdir -p "$TMP/jsondirs/sub1" "$TMP/jsondirs/sub2" "$TMP/gdepth/a/b" "$TMP/countorder/b"
: > "$TMP/countorder/a.txt"
printf 'x\n' > "$TMP/wrong.yml"
printf 'alpha\nexact\n' > exact.txt
printf 'Alpha\n' > smart.txt
mkdir -p cache
printf 'Signature: 8a477f597d28d172789f06886806bc55\n' > cache/CACHEDIR.TAG
printf 'x\n' > cache/x.txt
mkdir -p empty_dir
ln -s .. sub/loop
mkdir -p bdu_t/sub one
printf 'only\n' > one/only.txt
printf '123456789012' > bdu_t/a.txt
printf '123456' > bdu_t/sub/b.txt
printf '12345' > bdu_t/sub/c.txt
mkdir -p bdu_t_link
ln -s ../bdu_t/a.txt bdu_t_link/a_link

check_text() {
    if ! only_run "$1"; then return 0; fi
    name=$1; want_rc=$2; want=$3; shift 3
    "$@" >"$TMP/.out" 2>"$TMP/.err"
    rc=$?
    actual=$(cat "$TMP/.out")
    if [ "$rc" -ne "$want_rc" ]; then
        fail_case "$name" "exit $rc, want $want_rc (stderr: $(cat "$TMP/.err"))"
    elif [ "$actual" != "$want" ]; then
        fail_case "$name" "stdout differs (got: $(printf '%s' "$actual" | head -c 200))"
    else
        pass_case
    fi
}

check_sorted() {
    if ! only_run "$1"; then return 0; fi
    name=$1; want_rc=$2; want=$3; shift 3
    "$@" >"$TMP/.out" 2>"$TMP/.err"
    rc=$?
    actual=$(sort "$TMP/.out")
    if [ "$rc" -ne "$want_rc" ]; then
        fail_case "$name" "exit $rc, want $want_rc"
    elif [ "$actual" != "$want" ]; then
        fail_case "$name" "sorted stdout differs (got: $(printf '%s' "$actual" | head -c 200))"
    else
        pass_case
    fi
}

check_norm() {
    if ! only_run "$1"; then return 0; fi
    name=$1; want_rc=$2; norm=$3; want=$4; shift 4
    "$@" >"$TMP/.out" 2>"$TMP/.err"
    rc=$?
    actual=$(sed -E "$norm" <"$TMP/.out")
    if [ "$rc" -ne "$want_rc" ]; then
        fail_case "$name" "exit $rc, want $want_rc"
    elif [ "$actual" != "$want" ]; then
        fail_case "$name" "normalized stdout differs (got: $(printf '%s' "$actual" | head -c 200))"
    else
        pass_case
    fi
}

check_contains() {
    if ! only_run "$1"; then return 0; fi
    name=$1; want_rc=$2; needle=$3; shift 3
    "$@" >"$TMP/.out" 2>"$TMP/.err"
    rc=$?
    if [ "$rc" -ne "$want_rc" ]; then
        fail_case "$name" "exit $rc, want $want_rc"
    elif ! grep -F -- "$needle" "$TMP/.out" >/dev/null; then
        fail_case "$name" "stdout missing '$needle'"
    else
        pass_case
    fi
}

check_err() {
    if ! only_run "$1"; then return 0; fi
    name=$1; want_rc=$2; needle=$3; shift 3
    "$@" >"$TMP/.out" 2>"$TMP/.err"
    rc=$?
    if [ "$rc" -ne "$want_rc" ]; then
        fail_case "$name" "exit $rc, want $want_rc"
    elif ! grep -F -- "$needle" "$TMP/.err" >/dev/null; then
        fail_case "$name" "stderr missing '$needle' (got: $(cat "$TMP/.err"))"
    else
        pass_case
    fi
}

check_bytes() {
    if ! only_run "$1"; then return 0; fi
    name=$1; want_rc=$2; expected=$3; shift 3
    "$@" >"$TMP/.out" 2>"$TMP/.err"
    rc=$?
    printf '%b' "$expected" >"$TMP/.want"
    if [ "$rc" -ne "$want_rc" ]; then
        fail_case "$name" "exit $rc, want $want_rc"
    elif ! cmp -s "$TMP/.want" "$TMP/.out"; then
        fail_case "$name" "raw stdout differs"
    else
        pass_case
    fi
}

BG="$BIN_DIR/cgrep/bin/cgrep"
BF="$BIN_DIR/cfd/bin/cfd"
BD="$BIN_DIR/cdu/bin/cdu"

# ---------------- cgrep ----------------
check_text "cgrep literal single file" 0 "alpha one
alpha alpha
last alpha" "$BG" alpha alpha.txt
check_text "cgrep -n" 0 "1:alpha one
3:alpha alpha
5:last alpha" "$BG" -n alpha alpha.txt
check_text "cgrep -i" 0 "1:alpha one
2:two ALPHA
3:alpha alpha
5:last alpha" "$BG" -i -n alpha alpha.txt
check_text "cgrep -S smart case" 0 "1:Alpha" "$BG" -S -n alpha smart.txt
check_text "cgrep case-sensitive default" 1 "" "$BG" alpha smart.txt
check_text "cgrep -w" 0 "1:alpha one
3:alpha alpha
5:last alpha" "$BG" -w -n alpha alpha.txt
check_text "cgrep -x" 0 "1:alpha" "$BG" -x -n alpha exact.txt
check_text "cgrep -v" 0 "2:two ALPHA
4:beta" "$BG" -v -n alpha alpha.txt
check_text "cgrep -c single" 0 "3" "$BG" -c alpha alpha.txt
check_text "cgrep -l single" 0 "alpha.txt" "$BG" -l alpha alpha.txt
check_text "cgrep --files-without-match" 0 "sub/deep/log.log" "$BG" --files-without-match alpha sub/deep/log.log
check_text "cgrep -o" 0 "1:alpha
3:alpha
3:alpha
5:alpha" "$BG" -o -n alpha alpha.txt
check_text "cgrep --column" 0 "1:1:alpha one
3:1:alpha alpha
5:6:last alpha" "$BG" --column alpha alpha.txt
check_text "cgrep --vimgrep" 0 "alpha.txt:1:1:alpha one
alpha.txt:3:1:alpha alpha
alpha.txt:3:7:alpha alpha
alpha.txt:5:6:last alpha" "$BG" --vimgrep alpha alpha.txt
check_text "cgrep -C 1" 0 "3-alpha alpha
4:beta
5-last alpha" "$BG" -C 1 -n beta alpha.txt
check_text "cgrep -A 1" 0 "1:alpha one
2-two ALPHA
3:alpha alpha
4-beta
5:last alpha" "$BG" -A 1 -n alpha alpha.txt
check_text "cgrep -B 1" 0 "3-alpha alpha
4:beta" "$BG" -B 1 -n beta alpha.txt
check_text "cgrep -m 1" 0 "1:alpha one" "$BG" -m 1 -n alpha alpha.txt
check_text "cgrep -F literal" 0 "1:alpha one
3:alpha alpha
5:last alpha" "$BG" -F -n alpha alpha.txt
check_text "cgrep -e multiple" 0 "1:alpha one
3:alpha alpha
4:beta
5:last alpha" "$BG" -e alpha -e beta -n alpha.txt
check_contains "cgrep -f pattern file" 0 "alpha one" sh -c "printf 'alpha\\n' > '$TMP/pats.txt'; '$BG' -f '$TMP/pats.txt' -n alpha.txt"
check_sorted "cgrep --files default" 0 "./alpha.txt
./bdu_t/a.txt
./bdu_t/sub/b.txt
./bdu_t/sub/c.txt
./binary.dat
./cache/CACHEDIR.TAG
./cache/x.txt
./empty.txt
./exact.txt
./hard1.txt
./hard2.txt
./one/only.txt
./script.sh
./smart.txt
./sub/deep/log.log
./sub/notes.md" "$BG" --files .
check_sorted "cgrep --files --no-ignore" 0 "./alpha.txt
./bdu_t/a.txt
./bdu_t/sub/b.txt
./bdu_t/sub/c.txt
./binary.dat
./cache/CACHEDIR.TAG
./cache/x.txt
./empty.txt
./exact.txt
./hard1.txt
./hard2.txt
./ignored.txt
./one/only.txt
./script.sh
./smart.txt
./sub/deep/log.log
./sub/notes.md" "$BG" --no-ignore --files .
check_sorted "cgrep -t txt --files" 0 "./alpha.txt
./bdu_t/a.txt
./bdu_t/sub/b.txt
./bdu_t/sub/c.txt
./cache/x.txt
./empty.txt
./exact.txt
./hard1.txt
./hard2.txt
./one/only.txt
./smart.txt" "$BG" --files -t txt .
check_sorted "cgrep -T txt --files filtered" 0 "./binary.dat
./cache/CACHEDIR.TAG
./script.sh
./sub/deep/log.log
./sub/notes.md" "$BG" --files -T txt .
check_sorted "cgrep -g include" 0 "./sub/notes.md" "$BG" --files -g '*.md' .
check_sorted "cgrep -g exclude" 0 "./binary.dat
./cache/CACHEDIR.TAG
./script.sh
./sub/deep/log.log
./sub/notes.md" "$BG" --files -g '!*.txt' .
check_contains "cgrep --hidden" 0 "./.gitignore" "$BG" --hidden --files .
check_contains "cgrep -u" 0 "./ignored.txt" "$BG" -u --files .
check_contains "cgrep --type-list" 0 "txt: *.txt" "$BG" --type-list
check_text "cgrep stdin" 0 "2:bb" sh -c "printf 'aa\\nbb\\n' | '$BG' -n bb"
check_contains "cgrep --help" 0 "usage: bgrep" "$BG" --help
check_contains "cgrep --version" 0 "bgrep 0.1.9 (C+ port)" "$BG" --version
check_text "cgrep -- separator" 0 "alpha one
alpha alpha
last alpha" "$BG" -- alpha alpha.txt
check_text "cgrep binary skipped" 1 "" "$BG" alpha binary.dat
check_bytes "cgrep binary -a" 0 "alpha\000binary\n" "$BG" -a alpha binary.dat
check_err "cgrep missing path" 2 "No such file or directory" "$BG" alpha does_not_exist
check_err "cgrep invalid regex" 2 "invalid regular expression" "$BG" '[' alpha.txt
check_err "cgrep bad flag" 2 "unrecognized flag" "$BG" --bogus alpha alpha.txt
check_err "cgrep no pattern" 2 "no pattern" "$BG"
check_err "cgrep -o -v" 2 "--only-matching" "$BG" -o -v alpha alpha.txt
check_err "cgrep unknown type" 2 "unknown type" "$BG" -t nope --files .
check_text "cgrep -N" 0 "alpha.txt:alpha one
alpha.txt:alpha alpha
alpha.txt:last alpha" "$BG" -N alpha alpha.txt -H
check_text "cgrep -I" 0 "alpha one
alpha alpha
last alpha" "$BG" -I alpha alpha.txt -H

# ---------------- bfd ----------------
check_sorted "cfd default literal sub" 0 "sub/notes.md" "$BF" notes sub -t f --no-ignore
check_sorted "cfd regex default" 0 "alpha.txt
empty.txt
exact.txt
hard1.txt
hard2.txt
smart.txt" "$BF" '\.txt$' -t f -d 1
check_sorted "cfd -F literal" 0 "alpha.txt" "$BF" -F alpha.txt -t f -d 1
check_sorted "cfd -e txt" 0 "alpha.txt
bdu_t/a.txt
bdu_t/sub/b.txt
bdu_t/sub/c.txt
cache/x.txt
empty.txt
exact.txt
hard1.txt
hard2.txt
link.txt
one/only.txt
smart.txt" "$BF" -e txt
check_sorted "cfd -t d" 0 "bdu_t/
bdu_t/sub/
bdu_t_link/
cache/
empty_dir/
one/
sub/
sub/deep/" "$BF" -t d
check_sorted "cfd -t l" 0 "bdu_t_link/a_link
link.txt
sub/loop" "$BF" -t l
check_sorted "cfd -t x" 0 "script.sh" "$BF" -t x
check_sorted "cfd -t e" 0 "empty.txt
empty_dir/" "$BF" -t e
check_sorted "cfd -H -I -t f bdu_t" 0 "bdu_t/a.txt
bdu_t/sub/b.txt
bdu_t/sub/c.txt" "$BF" '' bdu_t -H -I -t f
check_sorted "cfd -E exclude" 0 "alpha.txt
bdu_t/a.txt
binary.dat
cache/CACHEDIR.TAG
cache/x.txt
empty.txt
exact.txt
hard1.txt
hard2.txt
one/only.txt
script.sh
smart.txt" "$BF" -E '*.md' -t f -d 2
check_sorted "cfd -d 1" 0 "alpha.txt
binary.dat
empty.txt
exact.txt
hard1.txt
hard2.txt
script.sh
smart.txt" "$BF" -d 1 -t f
check_sorted "cfd --min-depth 2" 0 "bdu_t/a.txt
cache/CACHEDIR.TAG
cache/x.txt
one/only.txt
sub/notes.md" "$BF" --min-depth 2 -t f -d 2
check_sorted "cfd --exact-depth 1" 0 "alpha.txt
binary.dat
empty.txt
exact.txt
hard1.txt
hard2.txt
script.sh
smart.txt" "$BF" --exact-depth 1 -t f
check_sorted "cfd -S +40b" 0 "alpha.txt
cache/CACHEDIR.TAG" "$BF" -S +40b -t f
check_sorted "cfd -S -20b" 0 "binary.dat
empty.txt
exact.txt
hard1.txt
hard2.txt
script.sh
smart.txt" "$BF" -S -20b -t f -d 1
check_sorted "cfd --changed-within 1y" 0 "alpha.txt
binary.dat
empty.txt
exact.txt
hard1.txt
hard2.txt
script.sh
smart.txt" "$BF" --changed-within 1y -t f -d 1
check_sorted "cfd --changed-before 1y" 0 "" "$BF" --changed-before 1y -t f -d 1
check_sorted "cfd -p full path" 0 "bdu_t/sub/b.txt
bdu_t/sub/c.txt
sub/deep/log.log
sub/notes.md" "$BF" -p 'sub/' -t f -d 3
check_sorted "cfd -i ignore case" 0 "alpha.txt" "$BF" -i 'ALPHA\.TXT' -d 1 -t f
check_sorted "cfd -g glob" 0 "sub/notes.md" "$BF" -g '*.md' -t f
check_sorted "cfd --no-ignore" 0 "alpha.txt
bdu_t/a.txt
bdu_t/sub/b.txt
bdu_t/sub/c.txt
binary.dat
cache/CACHEDIR.TAG
cache/x.txt
empty.txt
exact.txt
hard1.txt
hard2.txt
ignored.txt
one/only.txt
script.sh
smart.txt
sub/deep/log.log
sub/notes.md" "$BF" -I -t f
check_bytes "cfd -0" 0 "one/only.txt\000" "$BF" -0 -t f '' one
check_contains "cfd -a absolute" 0 "/alpha.txt" "$BF" -a -t f -d 1
check_text "cfd -q match" 0 "" "$BF" -q alpha.txt -t f -d 1
check_text "cfd -q no match" 1 "" "$BF" -q no_such_file -t f
check_text "cfd --max-results 1" 0 "alpha.txt" "$BF" --max-results 1 -t f -g alpha.txt
check_text "cfd -1" 0 "alpha.txt" "$BF" -1 -t f -g alpha.txt
check_err "cfd --show-errors" 1 "No such file or directory" "$BF" --show-errors x /nonexistent
check_text "cfd missing root" 1 "" "$BF" x /nonexistent
check_err "cfd bad flag" 2 "unsupported or unknown option" "$BF" --bogus
check_text "cfd -j accepted" 0 "alpha.txt" "$BF" -j 1 -1 -t f -g alpha.txt
check_sorted "cfd --hidden" 0 ".gitignore
.hidden/secret.txt
alpha.txt
bdu_t/a.txt
bdu_t/sub/b.txt
bdu_t/sub/c.txt
binary.dat
cache/CACHEDIR.TAG
cache/x.txt
empty.txt
exact.txt
hard1.txt
hard2.txt
one/only.txt
script.sh
smart.txt
sub/deep/log.log
sub/notes.md" "$BF" -H -t f
check_contains "cfd -u" 0 "ignored.txt" "$BF" -u -t f
check_sorted "cfd -L follow loop" 0 "alpha.txt" "$BF" '' alpha.txt -L -d 1 -t f
check_text "cfd --version" 0 "bfd 0.1.5 (C+ port)" "$BF" --version
check_contains "cfd --help" 0 "usage: bfd" "$BF" --help
check_text "cfd -- separator" 0 "alpha.txt" "$BF" -- alpha.txt

# ---------------- bdu ----------------
check_text "cdu -a -s" 0 "1	bdu_t" "$BD" -a -s bdu_t
check_text "cdu -b -s" 0 "23	bdu_t" "$BD" -b -s bdu_t
check_text "cdu -a -h -s" 0 "23	bdu_t" "$BD" -a -h -s bdu_t
check_text "cdu -a -B 1 -s" 0 "23	bdu_t" "$BD" -a -B 1 -s bdu_t
check_text "cdu -a -k -s" 0 "1	bdu_t" "$BD" -a -k -s bdu_t
check_text "cdu -a -m -s" 0 "1	bdu_t" "$BD" -a -m -s bdu_t
check_text "cdu -a -s -c" 0 "1	bdu_t
1	total" "$BD" -a -s -c bdu_t
check_text "cdu -a --paths-only top 2" 0 "bdu_t/a.txt
bdu_t/sub" "$BD" -a --paths-only --top 2 bdu_t
check_text "cdu --sort name" 0 "bdu_t/a.txt
bdu_t/sub
bdu_t/sub/b.txt" "$BD" -a --paths-only --top 3 --sort name bdu_t
check_text "cdu --sort count" 0 "bdu_t/sub
bdu_t/a.txt
bdu_t/sub/b.txt" "$BD" -a --paths-only --top 3 --sort count bdu_t
check_bytes "cdu -0" 0 "bdu_t/a.txt\000bdu_t/sub\000" "$BD" -a -0 --top 2 bdu_t
check_text "cdu --min-bytes" 0 "bdu_t/a.txt
bdu_t/sub
bdu_t/sub/b.txt" "$BD" -a --paths-only --min-bytes 6 bdu_t
check_text "cdu -t negative" 0 "bdu_t/sub/c.txt" "$BD" -a --paths-only -t -5 bdu_t
check_text "cdu -d 1 paths" 0 "bdu_t/a.txt
bdu_t/sub" "$BD" -a --paths-only -d 1 bdu_t
check_text "cdu --exclude" 0 "0	bdu_t" "$BD" -a -E '*.txt' -s bdu_t
check_text "cdu -a -S -B 1 -s" 0 "12	bdu_t" "$BD" -a -S -B 1 -s bdu_t
check_text "cdu --inodes -s" 0 "5	bdu_t" "$BD" --inodes -s bdu_t
check_contains "cdu --time" 0 "bdu_t" "$BD" --time -s -a bdu_t
check_text "cdu hardlink dedup" 0 "9	hard1.txt" "$BD" -b -s --min-bytes 1 hard1.txt hard2.txt
check_text "cdu -l count links" 0 "9	hard1.txt
9	hard2.txt" "$BD" -b -s -l hard1.txt hard2.txt
check_text "cdu -H follow arg" 0 "14	bdu_t_link" "$BD" -b -s -H bdu_t_link
check_text "cdu -L follow inner" 0 "12	bdu_t_link" "$BD" -b -s -L bdu_t_link
check_contains "cdu -L loop terminates" 0 "sub" "$BD" -a -s -L sub
check_contains "cdu --exclude-caches" 0 "0	cache" "$BD" -a --exclude-caches -s cache
check_contains "cdu --exclude-caches off" 0 "cache" "$BD" -a -s cache
check_err "cdu missing path" 1 "No such file or directory" "$BD" does_not_exist
check_err "cdu bad flag" 2 "unexpected argument" "$BD" --bogus
check_err "cdu unsupported tree" 2 "unexpected argument" "$BD" --tree
check_text "cdu --version" 0 "bdu 0.1.3 (C+ port)" "$BD" --version
check_contains "cdu --help" 0 "usage: bdu" "$BD" --help
check_norm "cdu ranked" 0 's/scan=[0-9]+ms/scan=0ms/; s/disk=[0-9.]+ [KMGTPE]?i?B/disk=FS/' "bdu: bdu_t  total=23 B (apparent; disk=FS)  files=3 symlinks=0 dirs=2 errors=0 scan=0ms

Largest directories:
        11 B    47.8%  [█████       ]  bdu_t/sub/ (2)

Largest files:
        12 B    52.2%  [██████      ]  bdu_t/a.txt
         6 B    26.1%  [███         ]  bdu_t/sub/b.txt
         5 B    21.7%  [██          ]  bdu_t/sub/c.txt" "$BD" -a bdu_t

# ---------------- extended coverage cases ----------------
mkdir -p special
mkfifo special/pipe
python3 -c 'import socket; s=socket.socket(socket.AF_UNIX); s.bind("special/sock"); s.close()'
printf 'first alpha\nsecond\nlast alpha' > special/nonl.txt

# bgrep extended
check_text "cgrep -s explicit" 0 "2:two ALPHA" "$BG" -s -n ALPHA alpha.txt
check_text "cgrep --no-heading" 0 "alpha one
alpha alpha
last alpha" "$BG" --no-heading alpha alpha.txt
check_text "cgrep -q match" 0 "" "$BG" -q alpha alpha.txt
check_text "cgrep -q no match" 1 "" "$BG" -q zzz alpha.txt
check_text "cgrep -c nonl" 0 "2" "$BG" -c alpha special/nonl.txt
printf 'alpha\nbeta\n' > "$TMP/pats2.txt"
check_text "cgrep -f multiple patterns" 0 "1:alpha one
3:alpha alpha
4:beta
5:last alpha" "$BG" -f "$TMP/pats2.txt" -n alpha.txt
check_err "cgrep -e needs value" 2 "needs a value" "$BG" -e
check_err "cgrep -f missing file" 2 "cannot read pattern file" "$BG" -f "$TMP/nope.pat" alpha.txt
check_err "cgrep -T unknown type" 2 "unknown type" "$BG" -T nope --files .
check_text "cgrep -A bad numeric" 2 "" "$BG" -A x alpha alpha.txt
check_text "cgrep -m bad numeric" 2 "" "$BG" -m x alpha alpha.txt
check_err "cgrep -e invalid regex" 2 "invalid regular expression" "$BG" -e '[' alpha.txt

# bfd extended
check_text "cfd -s case" 0 "alpha.txt" "$BF" -s 'alpha\.txt' -t f -d 1
check_text "cfd --exact" 0 "alpha.txt" "$BF" --exact alpha.txt -d 1 -t f
check_text "cfd --regex" 0 "alpha.txt" "$BF" --regex '^alpha' -d 1 -t f
check_text "cfd --literal" 0 "alpha.txt" "$BF" --literal alpha.txt -d 1 -t f
check_text "cfd --fixed-strings" 0 "alpha.txt" "$BF" --fixed-strings alpha.txt -d 1 -t f
check_sorted "cfd -e dot" 0 "alpha.txt
empty.txt
exact.txt
hard1.txt
hard2.txt
smart.txt" "$BF" -e .txt -t f -d 1
check_text "cfd --relative-path" 0 "alpha.txt" "$BF" -a --relative-path alpha -t f -d 1
check_text "cfd exact size" 0 "alpha.txt" "$BF" -S 48b -t f
check_sorted "cfd multiple sizes" 0 "cache/CACHEDIR.TAG" "$BF" -S +40b -S -46b -t f
check_text "cfd --has-results" 0 "" "$BF" --has-results alpha -t f -d 1
for unit in 60s 30min 24h 1d 7w 1mo 1y; do
    check_contains "cfd --changed-within $unit" 0 "alpha.txt" "$BF" --changed-within "$unit" -t f -d 1
done
check_text "cfd bad -S" 2 "" "$BF" -S nope
check_text "cfd bad -t" 2 "" "$BF" -t nope
check_text "cfd bad -d" 2 "" "$BF" -d abc
check_text "cfd bad --min-depth" 2 "" "$BF" --min-depth abc
check_text "cfd bad --exact-depth" 2 "" "$BF" --exact-depth abc
check_text "cfd bad -j" 2 "" "$BF" -j abc
check_text "cfd bad --max-results" 2 "" "$BF" --max-results 0
check_text "cfd bad changed-within" 2 "" "$BF" --changed-within nope
check_text "cfd bad changed-before" 2 "" "$BF" --changed-before nope
check_text "cfd missing value" 2 "" "$BF" -e
check_text "cfd invalid regex" 2 "" "$BF" '[' alpha.txt
check_text "cfd -t pipe" 0 "special/pipe" "$BF" '' special -t p
check_text "cfd -t socket" 0 "special/sock" "$BF" '' special -t s
check_contains "cfd -t fifo alias" 0 "special/pipe" "$BF" '' special -t fifo
check_text "cfd -t file alias" 0 "one/only.txt" "$BF" '' one -t file
check_contains "cfd -t directory alias" 0 "sub/deep/" "$BF" '' sub -t directory
check_text "cfd --no-follow" 0 "bdu_t_link/a_link" "$BF" '' bdu_t_link -t l -d 1 --no-follow
mkdir -p special/noaccess
chmod 000 special/noaccess
check_err "cfd --show-errors unreadable dir" 1 "Permission denied" "$BF" --show-errors x special/noaccess
chmod 755 special/noaccess

# bdu extended
check_contains "cdu --json root" 0 '"root":"bdu_t"' "$BD" -a --json --top 2 bdu_t
check_contains "cdu --json entries" 0 '"entries":[' "$BD" -a --json --top 2 bdu_t
check_contains "cdu --json empty" 0 '"total_entries":0' "$BD" -a --json empty_dir
check_contains "cdu --flat heading" 0 "Top entries:" "$BD" -a --flat --top 2 bdu_t
check_contains "cdu --flat entry" 0 "bdu_t/sub/ (2)" "$BD" -a --flat --top 2 bdu_t
check_text "cdu --si" 0 "23	bdu_t" "$BD" -a -h --si -s bdu_t
check_text "cdu --exclude-kernfs" 0 "1	bdu_t" "$BD" -a --exclude-kernfs -s bdu_t
check_text "cdu --no-tui" 0 "1	bdu_t" "$BD" -a --no-tui -s bdu_t
check_text "cdu -r" 0 "1	bdu_t" "$BD" -a -r -s bdu_t
check_text "cdu -x" 0 "1	bdu_t" "$BD" -a -x -s bdu_t
check_text "cdu -P" 0 "1	bdu_t" "$BD" -a -P -s bdu_t
check_text "cdu --block-size" 0 "3	bdu_t" "$BD" -a --block-size 10 -s bdu_t
check_text "cdu file root" 0 "1	alpha.txt" "$BD" -a -s alpha.txt
check_contains "cdu -t positive" 0 "bdu_t/sub" "$BD" -a --paths-only -t 6 bdu_t
check_err "cdu bad --sort" 2 "invalid option value" "$BD" --sort bogus -s bdu_t
check_err "cdu bad --top" 2 "invalid option value" "$BD" --top abc bdu_t
check_err "cdu bad -d" 2 "invalid option value" "$BD" -d abc bdu_t
check_err "cdu bad --min-bytes" 2 "invalid option value" "$BD" --min-bytes abc bdu_t
check_err "cdu bad -B" 2 "invalid option value" "$BD" -B abc bdu_t
check_err "cdu bad -t" 2 "invalid option value" "$BD" -t abc bdu_t
check_err "cdu bad --block-size" 2 "invalid option value" "$BD" --block-size=abc bdu_t

# ---------------- edge-case coverage ----------------
mkdir -p perm nopermdir dangdir many jsonx bigsizes cachetree/cache ign/dironly ign/sub/deep mtime_tree/sub oldtree walker/nopermdir
printf 'alpha line\n' > perm/file.txt
printf 'alpha line\n' > special/noperm.txt
chmod 000 special/noperm.txt
printf 'inside\n' > nopermdir/inside.txt
chmod 000 nopermdir
ln -sf no_such_target dangdir/dangling
ln -sf no_such_target walker/dangling
printf 'inside\n' > walker/nopermdir/inside.txt
chmod 000 walker/nopermdir
printf 'first\n2\n3\n4\n5\nlast\n' > gapctx.txt
ln -sf no_such_target oldtree/dangling
ln -sf /dev/null special/char_link
BLOCK_DEV=
for dev in /dev/disk0 /dev/loop0 /dev/sda /dev/nvme0n1; do
    if [ -b "$dev" ]; then BLOCK_DEV="$dev"; break; fi
done
if [ -z "$BLOCK_DEV" ]; then
    echo "note: no block device node found; bfd -t b tests will fail on this host" >&2
    BLOCK_DEV=/dev/null
fi
ln -sf "$BLOCK_DEV" special/block_link
printf 'x\n' > cachetree/top.txt
printf 'Signature: 8a477f597d28d172789f06886806bc55\n' > cachetree/cache/CACHEDIR.TAG
printf 'x\n' > cachetree/cache/x.txt
printf 'Alpha\n' > oldtree/upper.txt
printf 'alpha\n' > oldtree/old.txt
touch -t 200001010000 oldtree/old.txt
printf 'first alpha\nsecond\nthird\nalpha last\n' > longctx.txt
python3 - <<'PY2'
import os
with open('longline.txt','w') as f:
    f.write('x'*8000 + 'alpha\n')
with open('crlf.txt','wb') as f:
    f.write(b'alpha one\r\nbeta\r\n')
os.makedirs('many', exist_ok=True)
for i in range(200):
    with open('many/f%03d' % i, 'wb') as f: f.write(b'x')
os.makedirs('jsonx', exist_ok=True)
for name in ['q"uote', 'back\\slash', 'new\nline', 'tab\tchar', 'ctrl\x01char']:
    with open(os.path.join('jsonx', name), 'wb') as f: f.write(b'x')
import sys
for name, size in [('k2', 2048), ('k20', 20480), ('m', 2*1024**2), ('g', 2*1024**3), ('t', 2*1024**4), ('p', 2*1024**5)]:
    try:
        with open('bigsizes/'+name, 'wb') as f: f.truncate(size)
    except OSError as e:
        print('note: skipping bigsizes/%s: %s' % (name, e), file=sys.stderr)
        if os.path.exists('bigsizes/'+name): os.unlink('bigsizes/'+name)
os.makedirs('bigsizes/e_many', exist_ok=True)
try:
    for i in range(512):
        with open('bigsizes/e_many/f%03d' % i, 'wb') as f: f.truncate(2*1024**5)
except OSError as e:
    print('note: skipping bigsizes/e_many: %s' % e, file=sys.stderr)
    for root, dirs, files in os.walk('bigsizes/e_many', topdown=False):
        for f in files: os.unlink(os.path.join(root, f))
    os.rmdir('bigsizes/e_many')
os.makedirs('mtime_tree/sub', exist_ok=True)
with open('mtime_tree/sub/file','w') as f: f.write('x')
PY2
touch -t 200001010000 mtime_tree/sub
printf '# comment\n*.log\n*.txt\n!keep.txt\n/rootonly.md\ndironly/\nsub/deep/*\n' > ign/.gitignore
python3 - <<'PY2'
open('ign/.gitignore','a').write('x'*3000 + '\n')
PY2
printf 'ignored_by_ignore.txt\n' > ign/.ignore
printf 'ignored_by_fdignore.txt\n' > ign/.fdignore
for f in ignored.txt keep.txt rootonly.md ignored_by_ignore.txt ignored_by_fdignore.txt a.log; do printf 'x\n' > "ign/$f"; done
printf 'x\n' > ign/sub/rootonly.md
printf 'x\n' > ign/sub/deep/x.txt
printf 'x\n' > ign/dironly/inner.txt

# cgrep edge cases
check_err "cgrep unreadable file" 2 "Permission denied" "$BG" alpha special/noperm.txt
check_err "cgrep unreadable dir" 2 "Permission denied" "$BG" alpha nopermdir
check_text "cgrep empty stdin" 1 "" sh -c "printf '' | '$BG' -n alpha"
check_contains "cgrep long line" 0 "alpha" "$BG" alpha longline.txt
check_text "cgrep crlf" 0 "1:alpha one" "$BG" -n alpha crlf.txt
check_text "cgrep regex path" 0 "1:alpha one
3:alpha alpha
5:last alpha" "$BG" -n 'a.*a' alpha.txt
check_sorted "cgrep -c multi" 0 "alpha.txt:3
exact.txt:1" "$BG" -c alpha alpha.txt exact.txt
check_contains "cgrep context gap" 0 "--" "$BG" -n -C 1 -e first -e last gapctx.txt
check_err "cgrep --files missing root" 2 "No such file or directory" "$BG" --files /nonexistent
check_err "cgrep too many patterns" 2 "too many patterns" sh -c 'set --; i=0; while [ $i -lt 65 ]; do set -- "$@" -e "pat$i"; i=$((i+1)); done; exec "$0" "$@" alpha.txt' "$BG"
check_text "cgrep --regexp= equals" 0 "1:alpha one" "$BG" --regexp=alpha --max-count=1 -n alpha.txt
check_text "cgrep --after-context= equals" 0 "1:alpha one
2-two ALPHA" "$BG" --regexp=alpha --after-context=1 --max-count=1 -n alpha.txt
check_text "cgrep -B bad numeric" 2 "" "$BG" -B x alpha alpha.txt
check_text "cgrep -C bad numeric" 2 "" "$BG" -C x alpha alpha.txt
check_err "cgrep -f missing value" 2 "needs a value" "$BG" -f
check_text "cgrep long option" 2 "" sh -c 'exec "$0" "--$(python3 -c "print(\"x\"*300)")" alpha alpha.txt' "$BG"
check_sorted "cgrep ignore rules" 0 "ign/keep.txt
ign/sub/rootonly.md" "$BG" --files ign

# cfd edge cases
check_contains "cfd char type symlink" 0 "special/char_link" "$BF" -L '' special -t c
check_contains "cfd block type symlink" 0 "special/block_link" "$BF" -L '' special -t b
check_contains "cfd char-device alias" 0 "special/char_link" "$BF" -L '' special -t char-device
check_contains "cfd block-device alias" 0 "special/block_link" "$BF" -L '' special -t block-device
check_text "cfd old within" 0 "" "$BF" old oldtree -t f --changed-within 1d
check_text "cfd old before" 0 "oldtree/old.txt" "$BF" old oldtree -t f --changed-before 1d
check_text "cfd empty extension" 2 "" "$BF" -e '' -t f
check_text "cfd empty when" 2 "" "$BF" --changed-within '' -t f
check_text "cfd bad when" 2 "" "$BF" --changed-within 5x -t f
check_text "cfd nine sizes" 2 "" "$BF" -S 1 -S 2 -S 3 -S 4 -S 5 -S 6 -S 7 -S 8 -S 9 -t f
check_contains "cfd equals exclude" 0 "alpha.txt" "$BF" '' --exclude=nomatch -t f -d 1
check_text "cfd equals size" 0 "alpha.txt" "$BF" --size=48b -t f
check_text "cfd equals type" 0 "one/only.txt" "$BF" '' one --type=file
check_text "cfd long pattern" 2 "" sh -c 'exec "$0" "$(python3 -c "print(\"a\"*3000)")" -t f' "$BF"
check_text "cfd long option" 2 "" sh -c 'exec "$0" "--$(python3 -c "print(\"x\"*300)")"' "$BF"
check_text "cfd file root with slash" 0 "alpha.txt" "$BF" alpha.txt ./alpha.txt
check_text "cfd hidden file root" 0 ".hidden/secret.txt" "$BF" secret .hidden/secret.txt
check_text "cfd hidden file root on" 0 ".hidden/secret.txt" "$BF" -H secret .hidden/secret.txt
check_text "cfd file root no match" 0 "" "$BF" nomatch ./alpha.txt
check_text "cfd quiet file root" 0 "" "$BF" -q alpha.txt ./alpha.txt
check_contains "cfd -L loop" 0 "sub/deep/log.log" "$BF" -L '' sub -t f
check_text "cfd -t e unreadable dir" 0 "" "$BF" '' walker -t e
check_text "cfd uppercase literal" 0 "" "$BF" -F Alpha -d 1 -t f
check_err "cfd unreadable child show-errors" 0 "Permission denied" "$BF" --show-errors x walker
check_err "cfd dangling child show-errors" 0 "No such file or directory" "$BF" --show-errors -L x walker
check_sorted "cfd ignore rules" 0 "ign/keep.txt
ign/sub/rootonly.md" "$BF" '' ign -t f

# cdu edge cases
check_contains "cdu many inodes" 0 '"file_count":200' "$BD" -a --json --top 1 many
check_contains "cdu json escape quote" 0 '\"' "$BD" -a --json --top 10 jsonx
check_contains "cdu json escape backslash" 0 '\\' "$BD" -a --json --top 10 jsonx
check_contains "cdu json escape newline" 0 '\n' "$BD" -a --json --top 10 jsonx
check_contains "cdu json escape tab" 0 '\t' "$BD" -a --json --top 10 jsonx
check_contains "cdu json escape ctrl" 0 '\u0001' "$BD" -a --json --top 10 jsonx
check_contains "cdu exclude caches nested" 0 "cachetree" "$BD" -a --exclude-caches -s cachetree
check_contains "cdu exclude caches no tag" 0 "bdu_t" "$BD" -a --exclude-caches -s bdu_t
check_contains "cdu symlink operand" 0 "link.txt" "$BD" -a -s link.txt
check_contains "cdu dangling follow json" 0 '"error_count":1' "$BD" -a -L --json --top 1 dangdir
check_err "cdu dangling operand" 1 "No such file or directory" "$BD" -a -L -s dangdir/dangling
check_contains "cdu unreadable dir json" 0 '"error_count":1' "$BD" -a --json --top 1 nopermdir
check_contains "cdu mtime propagation" 0 "2026" "$BD" --time -a -s mtime_tree
check_contains "cdu human K" 0 "2.0K" "$BD" -a -h -s bigsizes/k2
check_contains "cdu human >=10" 0 "20K" "$BD" -a -h -s bigsizes/k20
check_contains "cdu human M" 0 "2.0M" "$BD" -a -h -s bigsizes/m
check_contains "cdu human G" 0 "2.0G" "$BD" -a -h -s bigsizes/g
check_contains "cdu human T" 0 "2.0T" "$BD" -a -h -s bigsizes/t
if [ -f bigsizes/p ]; then
    check_contains "cdu human P" 0 "2.0P" "$BD" -a -h -s bigsizes/p
else
    echo "SKIP bdu human P: filesystem cannot hold a 2 PiB sparse file" >&2
fi
if [ -f bigsizes/e_many/f000 ]; then
    check_contains "cdu human E" 0 "1.0E" "$BD" -a -h -s bigsizes/e_many
else
    echo "SKIP bdu human E: filesystem cannot hold PiB sparse files" >&2
fi
check_contains "cdu iec KiB" 0 "20.0 KiB" "$BD" -a bigsizes/k20
check_contains "cdu iec MiB" 0 "2.0 MiB" "$BD" -a bigsizes/m
check_contains "cdu iec GiB" 0 "2.0 GiB" "$BD" -a bigsizes/g
check_contains "cdu iec TiB" 0 "2.0 TiB" "$BD" -a bigsizes/t
check_contains "cdu disk ranked" 0 "(disk)" "$BD" bdu_t
check_contains "cdu top 1" 0 "bdu_t/sub/" "$BD" -a --top 1 bdu_t
check_contains "cdu symlink ranked" 0 "Largest symlinks:" "$BD" -a --top 5 bdu_t_link
check_contains "cdu plus threshold" 0 "bdu_t/a.txt" "$BD" -a --paths-only -t +5 bdu_t
check_contains "cdu --top equals" 0 "bdu_t/sub" "$BD" -a --paths-only --top=2 bdu_t
check_contains "cdu --sort equals" 0 "bdu_t/a.txt" "$BD" -a --paths-only --top=1 --sort=name bdu_t
check_contains "cdu --block-size equals" 0 "bdu_t" "$BD" -a --block-size=10 -s bdu_t
check_contains "cdu --exclude equals" 0 "bdu_t" "$BD" -a --exclude='x*' -s bdu_t
check_text "cdu closed stdout" 0 "" sh -c "'$BD' -a --paths-only bdu_t >&- 2>/dev/null"

chmod 755 nopermdir walker/nopermdir
chmod 644 special/noperm.txt

# ---------------- remaining reachable branches ----------------
printf 'x\n' > special/noext
printf 'k: v\n' > special/x.yml
printf 'alphabet\nxalpha\nalpha\nalpha beta\n' > words.txt
printf 'alpha\r' > crlf2.txt
mkdir -p gitdir/.git
printf 'x\n' > gitdir/visible.txt
printf 'x\n' > gitdir/.git/config
python3 - <<'PY2'
open('jsonx/carriage\rreturn','wb').write(b'x')
PY2

# cgrep remaining
check_contains "cgrep yaml type" 0 "special/x.yml" "$BG" --files -t yaml special
check_text "cgrep extensionless type filter" 0 "" "$BG" --files -t yaml special/noext
check_text "cgrep smart uppercase" 0 "1:Alpha" "$BG" -S -n Alpha smart.txt
check_text "cgrep word literal" 0 "3:alpha
4:alpha beta" "$BG" -w -n alpha words.txt
check_text "cgrep word regex" 0 "3:alpha
4:alpha beta" "$BG" -w -n 'al.ha' words.txt
check_contains "cgrep empty pattern" 0 "alpha one" "$BG" -n -e '' alpha.txt
check_contains "cgrep empty pattern -o" 0 "1:" "$BG" -o -n -e '' alpha.txt
check_text "cgrep line regex regex" 0 "3:alpha alpha
5:last alpha" "$BG" -x -n '.*alpha' alpha.txt
check_text "cgrep trailing CR no newline" 0 "alpha" "$BG" alpha crlf2.txt
check_contains "cgrep multi-file context gap" 0 "--" "$BG" -n -C 1 alpha alpha.txt exact.txt
check_text "cgrep -c -m 1" 0 "1" "$BG" -c -m 1 alpha alpha.txt
check_contains "cgrep vimgrep invert" 0 "two ALPHA" "$BG" --vimgrep -v alpha alpha.txt
check_contains "cgrep -o zero match" 0 "1:" "$BG" -o -n 'a*' alpha.txt
check_contains "cgrep -o -m 1" 0 "alpha" "$BG" -o -m 1 alpha alpha.txt
check_text "cgrep skip .git" 0 "gitdir/visible.txt" "$BG" --hidden --files gitdir
check_text "cgrep single file type filtered" 0 "" "$BG" --files -t md alpha.txt
check_err "cgrep fifo root" 2 "special/pipe" "$BG" --files special/pipe
check_text "cgrep long option equals" 2 "" sh -c 'exec "$0" "--$(python3 -c "print(\"x\"*300)")=y" alpha alpha.txt' "$BG"
check_text "cgrep quiet directory" 0 "" "$BG" -q alpha sub
check_text "cgrep files-without-match skip" 1 "" "$BG" --files-without-match alpha alpha.txt
check_contains "cgrep recursive dir search" 0 "alpha" "$BG" -n alpha special

# cfd remaining
check_text "cfd hidden basename root" 0 "" "$BF" '' .gitignore
check_text "cfd max-depth zero" 0 "" "$BF" '' -d 0 -t f
check_text "cfd size suffix k" 0 "" "$BF" -S 1k -t f -d 1
check_text "cfd size suffix m" 0 "" "$BF" -S 1m -t f -d 1
check_text "cfd size suffix g" 0 "" "$BF" -S 1g -t f -d 1
check_text "cfd size suffix t" 0 "" "$BF" -S 1t -t f -d 1
check_text "cfd size suffix ib" 0 "" "$BF" -S 1kib -t f -d 1
check_text "cfd bad size suffix" 2 "" "$BF" -S 5x -t f
check_text "cfd size overflow" 2 "" "$BF" -S 99999999999999999999k -t f
check_text "cfd print0 closed stdout" 0 "" sh -c "'$BF' -0 -t f -d 1 >&- 2>/dev/null"

# cdu remaining
check_contains "cdu json missing path" 1 '"total_bytes":0' "$BD" --json /nonexistent
check_contains "cdu json top1 break" 0 '"entries":[' "$BD" -a --json --top 1 bdu_t
check_contains "cdu summarize depth" 0 "bdu_t" "$BD" -s -d 1 bdu_t
check_contains "cdu gnu threshold neg" 0 "bdu_t" "$BD" -s -a -t -30 bdu_t
check_contains "cdu gnu threshold pos" 0 "bdu_t" "$BD" -s -t 10 bdu_t
check_contains "cdu human total" 0 "total" "$BD" -a -h -s -c bdu_t
check_contains "cdu inodes total" 0 "total" "$BD" --inodes -s -c bdu_t
check_text "cdu long option equals" 2 "" sh -c 'exec "$0" "--$(python3 -c "print(\"x\"*300)")=1"' "$BD"
check_text "cdu missing option value" 2 "" "$BD" --top
check_text "cdu bad -j" 2 "" "$BD" -j abc bdu_t
check_contains "cdu sort size" 0 "bdu_t" "$BD" -a --paths-only --top=1 --sort=size bdu_t
check_contains "cdu json escape CR" 0 '\r' "$BD" -a --json --top 10 jsonx
check_contains "cdu symlink top1" 0 "Largest symlinks:" "$BD" -a --top 1 bdu_t_link

# reachable coverage edge cases
check_text "cgrep wrong extension type" 0 "" "$BG" --files -t txt "$TMP/wrong.yml"
check_text "cgrep line regex -o" 0 "alpha" "$BG" -x -o alpha exact.txt
check_text "cgrep line regex multi pattern" 0 "1:alpha" "$BG" -x -e alpha.txt -e alpha -n exact.txt
check_contains "cgrep literal zero length -o" 0 "1:" "$BG" -F -o -n -e '' alpha.txt
check_text "cgrep files single root" 0 "alpha.txt" "$BG" --files alpha.txt
check_text "cgrep closed stdout" 0 "" sh -c "'$BG' alpha alpha.txt >&- 2>/dev/null"
check_text "cgrep closed stdout -o" 0 "" sh -c "'$BG' -o alpha alpha.txt >&- 2>/dev/null"
check_text "cfd long option equals" 2 "" sh -c 'exec "$0" "--$(python3 -c "print(\"x\"*300)")=1"' "$BF"
check_text "cfd exact no fold" 0 "alpha.txt" "$BF" --exact alpha.txt -t f
check_text "cfd print0 closed stdout match" 0 "" sh -c "'$BF' -0 -t f alpha . >&- 2>/dev/null"
check_contains "cdu json multiple dirs" 0 '"top_dirs":[' "$BD" -a --json --top 10 "$TMP/jsondirs"
check_text "cdu gnu skip nested files" 0 "23	bdu_t" "$BD" -b -d 0 bdu_t
check_contains "cdu gnu max depth dir" 0 "gdepth/a" "$BD" -k -d 1 "$TMP/gdepth"
check_text "cdu gnu threshold neg continue" 0 "" "$BD" -k -t -100 bdu_t
check_text "cdu gnu threshold pos continue" 0 "" "$BD" -k -t 999999 bdu_t
check_text "cdu valid threads" 0 "1	bdu_t" "$BD" -j 1 -a -s bdu_t
check_contains "cdu sort count" 0 "bdu_t/sub/" "$BD" -a --paths-only --top=10 --sort count bdu_t
check_contains "cdu sort count file first" 0 "a.txt" "$BD" -a --paths-only --top=10 --sort count "$TMP/countorder"
check_text "cfd bad size suffix extra" 2 "" "$BF" -S 1kx -t f
check_text "cfd size overflow k" 2 "" "$BF" -S 18446744073709551615k -t f
check_text "cfd size overflow m" 2 "" "$BF" -S 18446744073709551615m -t f
check_text "cfd size overflow g" 2 "" "$BF" -S 18446744073709551615g -t f
check_text "cfd size overflow t" 2 "" "$BF" -S 18446744073709551615t -t f

echo "CLI_TOOL_TESTS $((pass + fail)) $pass $fail"
[ "$fail" -eq 0 ]
