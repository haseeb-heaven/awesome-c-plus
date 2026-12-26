name=world
empty=
echo "hello ${name}!" '${name}' ${#name}
echo "${unset:-default}" "${empty:-default}" "${empty-default}"
echo "${unset:=assigned}" "$unset"
echo "${name:+set}" "${unset:+unset}"
path=/usr/local/bin/tool.sh
echo ${path#*/} ${path##*/} ${path%.sh} ${path%%.*}
x=12345
echo ${x#1} ${x%5}
