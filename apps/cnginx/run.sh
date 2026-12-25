#!/usr/bin/env bash
# Run cnginx.
#   ./run.sh [-c conf] [-p prefix] [extra cnginx args...]
set -euo pipefail
cd "$(dirname "$0")"
if [ -x bin/cnginx ]; then BIN=bin/cnginx; else BIN=dist/cnginx-macos-arm64; fi
if [ ! -x "$BIN" ]; then
  echo "cnginx is not built yet: run ./build.sh first" >&2
  exit 1
fi
if [ "$#" -eq 0 ]; then
  set -- -c examples/nginx.conf -p .
fi
exec "$BIN" "$@"
