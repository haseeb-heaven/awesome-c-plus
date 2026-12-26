#!/usr/bin/env bash
# Run cduck from the source tree (builds on first use).
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
[ -x "$DIR/bin/cduck" ] || "$DIR/build.sh" >/dev/null
exec "$DIR/bin/cduck" "$@"
