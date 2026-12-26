a=7
b=3
echo $((a + b)) $((a - b)) $((a * b)) $((a / b)) $((a % b))
echo $((a > b ? a : b)) $(( (a + b) * 2 )) $((1 << 4)) $((0xff & 0x0f))
x=1
echo $((x = x + 4)) $x $((x - 1)) $x
