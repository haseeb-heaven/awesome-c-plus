! true
false | true
true && echo yes || echo no
a && b && c || d && e
cmd1 | cmd2 | cmd3
echo one &
echo two &
(
    cd /tmp && pwd
) | sed 's|/tmp|TMP|'
{
    echo brace
    echo group
} | wc -l
exec 3>&1 4<&0
echo err 2>&1 1>/dev/null
