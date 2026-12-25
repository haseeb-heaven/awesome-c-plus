#!/usr/bin/env bash
# Run the interactive batatui dashboard demo (builds first if needed).
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/batatui ] || ./build.sh
exec ./bin/batatui demo "$@"
