#!/usr/bin/env bash
# Build (if needed) and run the C+ blood-benchmarks ports.
#   ./run.sh                 build + run every workload 3 times
#   ./run.sh --reps 5        override the repetition count
#   ./run.sh --only json     filter by workload name substring
set -euo pipefail
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$DIR"
PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH:$PATH"
[ -x bin/json_dom ] || ./build.sh
exec python3 bench.py "$@"
