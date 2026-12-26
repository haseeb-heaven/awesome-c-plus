d="$1"
echo hello > "$d/a.txt"
cat < "$d/a.txt"
echo world >> "$d/a.txt"
cat "$d/a.txt"
printf '%s\n' "alpha beta" | cat | tr a-z A-Z
echo "line1" | { read x; echo "got:$x"; }
ls /nonexistent 2>/dev/null || echo "stderr-hidden"
{ echo out; echo err >&2; } > "$d/out.txt" 2> "$d/err.txt"
cat "$d/out.txt"; cat "$d/err.txt"
echo "both" &> "$d/both.txt"; cat "$d/both.txt"
cat <<HD
plain $((1+2))
line two
HD
cat <<'NOEXP'
literal $((1+2))
NOEXP
cat <<-INDENT
	tab stripped
		more
	INDENT
seq 1 5 | grep -E '^[24]$' | while read n; do echo "picked:$n"; done
if echo piped | grep -q piped; then echo grep-q-ok; fi
