echo 'single $HOME `x` "q"'
echo "double 'q' \$literal \"quoted\" \\"
x="a b"
echo [$x]
echo ["$x"]
echo a\ b
printf '<%s>\n' "$x" $x
echo end
