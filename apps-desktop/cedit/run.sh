#!/usr/bin/env bash
# Build cedit if needed and launch the editor: ./run.sh [file.md]
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="$DIR/bin/cedit"
if [ ! -x "$BIN" ]; then
  bash "$DIR/build.sh"
fi
exec "$BIN" "$@"
