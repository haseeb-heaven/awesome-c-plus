#!/usr/bin/env bash
# Build (if needed) and run csqlite.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/csqlite ] || ./build.sh
exec bin/csqlite "$@"
