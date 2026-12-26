#!/bin/bash
# Bash-style extensions accepted by cshell-parser (documented in the README).
echo $'tab\there' $"localized"
echo ${name//old/new} ${name:1:2} ${arr[@]} ${!prefix}
cat <<< "here string"
cmd1 |& cmd2
echo hi &> all.log
echo hi &>> all.log
