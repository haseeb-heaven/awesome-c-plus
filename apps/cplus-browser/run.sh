#!/usr/bin/env bash
# Build (if needed) and run cplus-browser.
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="$PROJECT_DIR/bin/cplus-browser"
if [ ! -x "$BIN" ]; then
  "$PROJECT_DIR/build.sh" --release >/dev/null
fi
exec "$BIN" "$@"
