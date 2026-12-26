#!/usr/bin/env bash
# Run ccplus from the source tree (builds it first when needed).
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/ccplus ]; then
  bash build.sh
fi
exec ./bin/ccplus "$@"
