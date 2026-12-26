who=shell
cat <<EOF
hello $who
sum=$((2 + 3))
EOF
cat <<'EOF'
literal $who and $(not run)
EOF
cat <<-TABBED
	tab stripped
	TABBED
cat <<EOF | tr a-z A-Z
piped $who
EOF
