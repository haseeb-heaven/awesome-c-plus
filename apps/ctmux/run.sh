#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/ctmux ]; then
  ./build.sh
fi
exec bin/ctmux "$@"
