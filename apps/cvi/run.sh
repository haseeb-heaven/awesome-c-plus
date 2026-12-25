#!/usr/bin/env bash
# Launch the built cvi binary (builds it first if it is missing).
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ ! -x "$HERE/bin/cvi" ]; then
  "$HERE/build.sh" >/dev/null
fi
exec "$HERE/bin/cvi" "$@"
