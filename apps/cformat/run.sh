#!/usr/bin/env bash
# Run cformat, building it first when bin/cformat is missing.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
if [ ! -x "$HERE/bin/cformat" ]; then
  bash "$HERE/build.sh" >/dev/null
fi
exec "$HERE/bin/cformat" "$@"
