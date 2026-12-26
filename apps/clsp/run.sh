#!/usr/bin/env bash
# Build clsp if needed, then run it with the given arguments.
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ ! -x "$PROJECT_DIR/bin/clsp" ]; then
  bash "$PROJECT_DIR/build.sh" >/dev/null
fi
exec "$PROJECT_DIR/bin/clsp" "$@"
