#!/usr/bin/env bash
# Build (if needed) and run cmemprof.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cmemprof ] && [ -e bin/libcmemprof.dylib -o -e bin/libcmemprof.so ] || ./build.sh >/dev/null
exec ./bin/cmemprof "$@"
