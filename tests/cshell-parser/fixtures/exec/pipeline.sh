true && echo and-ok
false || echo or-ok
! false && echo bang-ok
echo a b c | tr ' ' '\n' | wc -l
echo x > /dev/null 2>&1 && echo redirect-ok
(echo one; echo two) | sort -r
x=5; [ "$x" -eq 5 ] && echo assign-ok
{ echo g1; echo g2; } > /tmp/cshell_exec_group.$$ ; wc -l < /tmp/cshell_exec_group.$$ ; rm -f /tmp/cshell_exec_group.$$
