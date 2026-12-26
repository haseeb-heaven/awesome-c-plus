for i in 1 2 3; do echo "for$i"; done
for i; do echo "noin$i"; done
n=0
while [ $n -lt 3 ]; do n=$((n+1)); [ $n -eq 2 ] && continue; echo "w$n"; done
u=0
until [ $u -ge 2 ]; do u=$((u+1)); echo "u$u"; done
if false; then echo bad; elif true; then echo elif-ok; else echo bad2; fi
case apple in
  banana) echo fruit-banana ;;
  a*) echo fruit-a ;;
  *) echo other ;;
esac
case zzz in x|y) echo xy ;; *) echo zz ;; esac
f() { local msg="in:$1"; echo "$msg"; if [ "$1" = "stop" ]; then return 3; fi; echo after; }
f go; echo "st=$?"
f stop; echo "st=$?"
fact() { if [ "$1" -le 1 ]; then echo 1; else echo $(( $1 * $(fact $(( $1 - 1 )) ) )); fi; }
echo "fact5=$(fact 5)"
g() { for i in a b c; do [ "$i" = b ] && break; echo "g$i"; done; }
g
true && echo and-yes
false || echo or-yes
false && echo and-no || echo or-no
( x=sub; echo "sub:$x" ); echo "outer:${x:-unset}"
{ echo brace1; echo brace2; } | tr a-z A-Z
! false
echo "neg=$?"
