#!/usr/bin/env bash
# Build (if needed) and run cprometheus.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cprometheus ] || ./build.sh >/dev/null
exec ./bin/cprometheus "$@"
