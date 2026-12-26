cat <<EOF
hello $USER
today is $(date +%Y)
EOF
cat <<'EOF'
no $expansion here
EOF
cat <<-INDENTED
	leading tab is stripped
INDENTED
cat <<FIRST
first body
FIRST
cat <<SECOND
second body
SECOND
cat <<EOF | tr a-z A-Z
piped heredoc
EOF
