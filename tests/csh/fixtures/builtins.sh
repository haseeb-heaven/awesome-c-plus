d="$1"
printf '%s|%d|%05d|%x|%X|%o|%c|%%\n' str 42 7 255 255 8 ok
printf '%-6s|%6s|%.2s\n' left right hello
cd "$d"
[ "$(pwd)" = "$d" ] && echo pwd-matches
mkdir sub
cd sub
[ "$(pwd)" = "$d/sub" ] && echo pwd-sub-ok
cd ..
cd - >/dev/null
[ "$(pwd)" = "$d" ] && echo cd-dash-ok
cd "$d"
type echo | grep -q builtin && echo type-builtin
command -v true >/dev/null && echo command-v-ok
v=$(command -v cat); [ -n "$v" ] && echo command-v-path
eval 'ev=42; echo eval-$ev'
set -- a b c
echo "$#:$1:$2:$3"
shift
echo "$#:$1"
unset ev; echo "unset:${ev:-gone}"
x=1; unset x; echo "unset:${x:-gone}"
alias greet='echo hi-alias'
greet there
unalias greet
type greet >/dev/null 2>&1 || echo unalias-ok
export EXPORTED=yes
echo "exported=$EXPORTED"
sh -c 'echo "child=$EXPORTED"'
readonly RO=const
( RO=new ) 2>/dev/null
echo "readonly=$RO"
umask 022
umask
printf 'libvar=42\n' > "$d/lib.sh"
. "$d/lib.sh"
echo "sourced=$libvar"
test 1 -eq 1 && echo test-eq
[ -n "abc" ] && echo bracket-nonempty
[ ! -z "abc" ] && echo bracket-not-empty
[ "a" = "a" -a "b" != "c" ] && echo bracket-and
[ 1 -eq 1 -o 2 -eq 3 ] && echo bracket-or
[ -f "$d/lib.sh" ] && echo file-test
printf 'one two three\n' | { read a b; echo "read:$a:$b"; }
printf 'r1\nr2\n' | { read line; echo "got:$line"; }
