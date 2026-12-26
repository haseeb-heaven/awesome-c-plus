for f in one two three; do
    case $f in
        one) echo 1 ;;
        t*) echo "t-word: $f" ;;
        *) echo "other: $f" ;;
    esac
done
i=0
while [ $i -lt 3 ]; do
    i=$((i + 1))
    if [ $i -eq 2 ]; then continue; fi
    echo "i=$i"
done
until [ $i -ge 5 ]; do
    i=$((i + 1))
    echo "u=$i"
done
if false; then echo no; elif true; then echo yes; else echo no; fi
