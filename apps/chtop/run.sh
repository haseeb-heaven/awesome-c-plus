#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/chtop ]; then
  ./build.sh
fi
exec bin/chtop "$@"
