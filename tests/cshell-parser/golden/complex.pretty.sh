set -eu
prog=${0##*/}
verbose=0
outfile=
usage() {
    echo "usage: $prog [-v] [-o FILE] input..." >&2
    exit 2
}
while [ $# -gt 0 ]; do
    case $1 in
        -v)
            verbose=1
        ;;
        -o)
            shift
            [ $# -gt 0 ] || usage
            outfile=$1
        ;;
        -o*)
            outfile=${1#-o}
        ;;
        -h|--help)
            usage
        ;;
        --)
            shift
            break
        ;;
        -*)
            echo "$prog: unknown option: $1" >&2
            usage
        ;;
        *)
            break
        ;;
    esac
    shift
done
[ $# -gt 0 ] || usage
[ -n "$outfile" ] || outfile=$(mktemp)
: >"$outfile"
rc=0
for f in "$@"; do
    if [ ! -r "$f" ]; then
        echo "$prog: cannot read $f" >&2
        rc=1
        continue
    fi
    lines=$(wc -l <"$f")
    words=$(wc -w <"$f")
    printf '%-30s %6d lines %6d words\n' "$f" "$lines" "$words" >>"$outfile"
    if [ "$verbose" -eq 1 ]; then
        cat "$f" | sed 's/^/  | /' >&2
    fi
done
cat "$outfile" | sort -k1,1 && exit $rc
