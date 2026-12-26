#!/usr/bin/env bash
# Run cgimp from the project folder: ./run.sh gui samples/landscape.png
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="$HERE/bin/cgimp"
if [ ! -x "$BIN" ]; then
  "$HERE/build.sh" >/dev/null
fi
exec "$BIN" "$@"
