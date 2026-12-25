#!/usr/bin/env bash
# Build (if needed) and run rivet-actors.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/rivet-actors ] || ./build.sh
exec bin/rivet-actors "$@"
