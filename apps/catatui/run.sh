#!/usr/bin/env bash
# Run the interactive catatui dashboard demo (builds first if needed).
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/catatui ] || ./build.sh
exec ./bin/catatui demo "$@"
