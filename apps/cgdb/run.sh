#!/usr/bin/env bash
# Launch cgdb from the project folder (builds on first use).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ ! -x "$HERE/bin/cgdb" ]; then
  "$HERE/build.sh" >/dev/null
fi
exec "$HERE/bin/cgdb" "$@"
