seq_cmd() {
    echo alpha
    echo beta
    echo gamma
}
seq_cmd | while read -r w; do
    echo "word: $w"
done
for n in 1 2 3 4; do
    [ $((n % 2)) -eq 0 ] && echo "even $n" || echo "odd $n"
done
