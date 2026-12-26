#!/usr/bin/env bash
# Launch cmc (builds first if needed).
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cmc ] || ./build.sh
exec ./bin/cmc "$@"
