#!/usr/bin/env bash
# Launch the cdbstudio desktop GUI against a database or CSV file.
# Usage: ./run.sh <file.db|file.csv> [extra args]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
if [ ! -x "$HERE/bin/cdbstudio" ]; then
  bash "$HERE/build.sh" >/dev/null
fi
exec "$HERE/bin/cdbstudio" "$@"
