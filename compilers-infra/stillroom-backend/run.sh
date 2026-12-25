#!/usr/bin/env bash
# Build (if needed) and run stillroom.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/stillroom ] || ./build.sh
exec bin/stillroom "$@"
