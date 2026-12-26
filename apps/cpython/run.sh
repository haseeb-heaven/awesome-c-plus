#!/usr/bin/env bash
# Build (if needed) and run cpython.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cpython ] || ./build.sh
exec bin/cpython "$@"
