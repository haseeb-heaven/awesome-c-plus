#!/bin/sh
# Run the fixed CLI benchmark suite against a set of tool binaries.
#
# Usage:
#   benchmarks/cli/run_suite.sh [--repeats N] [--corpus DIR] [--tsv FILE]
#                               [--only TOOL] TOOL=BINARY [TOOL=BINARY ...]
#
# Examples:
#   # Blood prebuilt binaries (macOS arm64 archives)
#   benchmarks/cli/run_suite.sh --repeats 11 \
#       bgrep=~/blood-bin/bgrep-0.1.9/bgrep bfd=~/blood-bin/bfd-0.1.5/bfd \
#       bdu=~/blood-bin/bdu-0.1.3/bdu bjq=~/blood-bin/bjq-0.1.2/bjq \
#       bawk=~/blood-bin/bawk-0.1.3/bawk \
#       blood-tools=~/blood-bin/blood-tools-0.2.1/blood-tools \
#       casket=~/blood-bin/casket-0.1.0/casket
#
#   # C+ ports: same script, C+ binary paths and C+ port names
#   benchmarks/cli/run_suite.sh --repeats 11 cgrep=build/app/cgrep cfd=build/app/cfd
#
# The corpus is generated on first use and is deterministic; results are
# verified against expected.json so a binary that skips work fails.
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repeats=11
corpus="$script_dir/out/corpus"
tsv=""
only=""
pairs=""

while [ $# -gt 0 ]; do
    case "$1" in
        --repeats) repeats=$2; shift 2 ;;
        --corpus) corpus=$2; shift 2 ;;
        --tsv) tsv=$2; shift 2 ;;
        --only) only=$2; shift 2 ;;
        --*) echo "unknown option: $1" >&2; exit 2 ;;
        *=*) pairs="$pairs $1"; shift ;;
        *) echo "expected TOOL=BINARY, got: $1" >&2; exit 2 ;;
    esac
done

if [ -z "$pairs" ]; then
    echo "usage: run_suite.sh [--repeats N] [--corpus DIR] [--tsv FILE] [--only TOOL] TOOL=BINARY ..." >&2
    exit 2
fi

if [ ! -d "$corpus" ]; then
    python3 "$script_dir/gen_corpus.py" "$corpus" >&2
fi

status=0
for pair in $pairs; do
    tool=${pair%%=*}
    binary=${pair#*=}
    if [ -n "$only" ] && [ "$only" != "$tool" ]; then
        continue
    fi
    if [ ! -x "$binary" ]; then
        echo "FAIL $tool: binary not executable: $binary" >&2
        status=1
        continue
    fi
    set -- --binary "$binary" --tool "$tool" --repeats "$repeats" --corpus "$corpus"
    if [ -n "$tsv" ]; then
        set -- "$@" --tsv "$tsv"
    fi
    python3 "$script_dir/measure.py" "$@" || status=1
done
exit $status
