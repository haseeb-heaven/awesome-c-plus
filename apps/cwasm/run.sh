#!/usr/bin/env bash
# Run cwasm from the source tree (builds it first when needed).
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/cwasm ]; then
  bash build.sh
fi
exec ./bin/cwasm "$@"
