#!/usr/bin/env bash
# Run cwireshark (builds first if needed).
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cwireshark ] || ./build.sh
exec ./bin/cwireshark "$@"
