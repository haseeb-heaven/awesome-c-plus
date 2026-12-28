#!/usr/bin/env bash
# Run cplus-browser-agent, building it first if bin/cplus-browser-agent is missing.
set -euo pipefail
cd "$(dirname "$0")"
BIN="bin/cplus-browser-agent"
if [ ! -x "$BIN" ]; then
  bash ./build.sh --release
fi
exec "$BIN" "$@"
