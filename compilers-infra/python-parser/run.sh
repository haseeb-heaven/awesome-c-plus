#!/usr/bin/env bash
# Build (if needed) and run python-parser.
set -euo pipefail
cd "$(dirname "$0")"
[ -x bin/python-parser ] || ./build.sh
exec bin/python-parser "$@"
