#!/bin/sh
# Basic POSIX commands: words, quoting, pipelines and redirections.
echo "hello, world" | tr a-z A-Z > out.txt 2>&1
printf '%s\n' one two three | wc -l
cat < in.txt >> out.txt
VAR=1 OTHER=2 env | sort
PATH=/usr/bin:/bin command -v ls > /dev/null
