#!/usr/bin/env bash
# Run Fleam IDE. Usage: apps/fleam-ide/run.sh [folder]
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
BIN="$HERE/bin/fleam-ide"

if [ ! -x "$BIN" ]; then
  "$HERE/build.sh"
fi

exec "$BIN" "${1:-$PWD}"
