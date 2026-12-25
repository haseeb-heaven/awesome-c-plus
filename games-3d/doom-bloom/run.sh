#!/usr/bin/env bash
# Build doom-bloom if needed and launch it: ./run.sh [--proof ...]
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="$DIR/bin/doom-bloom"
if [ ! -x "$BIN" ]; then
  bash "$DIR/build.sh"
fi
if [ -z "${DOOM_WAD:-}" ]; then
  for cand in "$DIR/doom1.wad" "$DIR/../../doom1.wad"; do
    if [ -f "$cand" ]; then export DOOM_WAD="$cand"; break; fi
  done
fi
exec "$BIN" "$@"
