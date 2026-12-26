#!/usr/bin/env bash
# Run the locally built cssh (builds first when bin/cssh is missing).
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -x bin/cssh ]; then
  ./build.sh
fi
exec ./bin/cssh "$@"
