#!/usr/bin/env bash
# Build cedit if needed and launch the editor.
#   bash apps/cedit/run.sh [file.md]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
BIN="$HERE/bin/cedit"
if [ ! -x "$BIN" ] || [ "$HERE/src/cedit.cp" -nt "$BIN" ]; then
    bash "$HERE/build.sh" --debug >&2
fi
exec "$BIN" "$@"
