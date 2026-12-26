#!/usr/bin/env bash
# Run ccurl from the project folder, building it first if needed.
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ ! -x "$PROJECT_DIR/bin/ccurl" ]; then
  "$PROJECT_DIR/build.sh" >/dev/null
fi
exec "$PROJECT_DIR/bin/ccurl" "$@"
