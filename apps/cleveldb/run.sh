#!/usr/bin/env bash
# Build (if needed) and run cleveldb.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
if [ ! -x "$HERE/bin/cleveldb" ]; then
  "$HERE/build.sh" >/dev/null
fi
exec "$HERE/bin/cleveldb" "$@"
