#!/usr/bin/env bash
# Run cproto from the source tree (builds it first when the binary is missing).
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/cproto ] || [ apps/cproto/src/cproto.cp -nt bin/cproto ] 2>/dev/null; then
  bash build.sh
fi
exec ./bin/cproto "$@"
