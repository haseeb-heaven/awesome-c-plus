#!/usr/bin/env bash
# Start credis on 127.0.0.1:6379 with the data directory next to this script.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/credis ] || ./build.sh >/dev/null
exec ./bin/credis --port "${CREDIS_PORT:-6379}" --dir "${CREDIS_DIR:-$PWD}" "$@"
