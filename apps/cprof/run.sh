#!/usr/bin/env bash
# Build (if needed) and run cprof from the source tree.
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/cprof ] || { [ "$(uname -s)" = "Darwin" ] && [ ! -f bin/libcprof_agent.dylib ]; }; then
  bash build.sh >/dev/null
fi
exec ./bin/cprof "$@"
