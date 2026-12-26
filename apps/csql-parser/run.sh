#!/usr/bin/env bash
# Build (if needed) and run csql-parser.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/csql-parser ] || ./build.sh
exec bin/csql-parser "$@"
