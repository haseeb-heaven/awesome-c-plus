#!/usr/bin/env bash
# Backwards-compatible entry point for the upstream `run_demos.sh` name.
# Delegates to run_all.sh, which builds (honoring $CPLUS) and runs every demo.
set -euo pipefail
exec "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/run_all.sh" "$@"
