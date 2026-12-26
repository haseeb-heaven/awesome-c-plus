echo "$name" ${name} ${#name} ${name:-fallback} ${name:=assigned}
echo ${name#prefix} ${name##*/} ${name%suffix} ${name%%.*} ${name:+set}
echo $((1 + 2 * 3)) $((x += 2)) $(((a + b) % c)) $((a ? b : c))
echo $(echo "nested $(printf '%s' inner)") `echo backquote`
echo 'single quoted $not expanded' "double quoted \$escaped"
echo $'tab\tnewline\n' $'hex\x41'
echo "$@" "$*" $# $? $$ $! $-
echo a\ b escaped\ space "" '' $x.y
f=$1
