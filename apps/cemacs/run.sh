#!/usr/bin/env bash
# Run the built cemacs binary (builds first if needed).
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cemacs ] || ./build.sh
exec ./bin/cemacs "$@"
