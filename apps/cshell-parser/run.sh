#!/usr/bin/env bash
# Build (if needed) and run cshell-parser.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/cshell-parser ] || ./build.sh
exec bin/cshell-parser "$@"
