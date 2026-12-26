echo "double" 'single' mixed"q"uote
echo "spaces   kept" a\ b
v="a b c"
echo $v "$v"
echo "nested $(echo "inner $(printf '%s' deep)")"
echo `echo backtick`
echo "dollar: \$notvar"
printf '%s|%s\n' "x" 'y'
