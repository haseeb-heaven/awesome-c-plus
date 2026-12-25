#!/usr/bin/env bash
# Build (if needed) and run cplusdb.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cplusdb ] || ./build.sh
exec bin/cplusdb "$@"
