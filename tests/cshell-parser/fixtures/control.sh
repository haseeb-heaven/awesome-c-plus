if [ -f "$1" ]; then
    echo file
elif [ -d "$1" ]; then
    echo dir
else
    echo other
fi

while read -r line; do
    echo "line: $line"
done < input.txt

until false; do
    break
done

for item in alpha beta gamma; do
    echo "$item"
done

for arg; do
    echo "arg: $arg"
done

for i in 1 2 3; do
    if [ "$i" -eq 2 ]; then
        continue
    fi
    echo "$i"
done

case "$mode" in
    start|run)
        echo "starting"
        ;;
    stop)
        echo "stopping"
        ;;
    *)
        echo "unknown: $mode" >&2
        ;;
esac
