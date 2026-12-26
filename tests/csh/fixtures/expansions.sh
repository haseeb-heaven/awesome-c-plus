v=hello
echo "$v" "${v}world" "${unset:-default}" "${v:+set}" "${unset:+none}"
echo ${#v}
p=path/to/file.tar.gz
echo "${p#*/}" "${p##*/}" "${p%.*}" "${p%%.*}"
n=3
echo $((n+4)) $((n*2)) $(((n+1)*(n-1))) $((n > 2 ? 10 : 20))
i=5; i=$((i+1)); echo $i; echo $((i+=2)) $i
echo $(echo nested $(echo deep))
echo `echo backtick`
echo "$(printf 'a\nb\nc\n')"
IFS=:
s="a:b::c"
printf '<%s>' $s; echo
set -- one two "three four"
echo $# "$1" "$2" "$3"
for a in "$@"; do echo "arg:$a"; done
set --
echo $#
