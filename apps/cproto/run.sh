#!/usr/bin/env bash
# Run cproto from the source tree (builds it first when needed).
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/cproto ]; then
  bash build.sh
fi
exec ./bin/cproto "$@"
