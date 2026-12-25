#!/bin/sh
# Bounded audit gate for cgrep, cfd and cdu: functional suites plus the seeded
# argument fuzz. Optional SANITIZER=1 builds address+undefined variants first.
# Usage: BIN_DIR=build sh tests/audit/run_audit.sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BIN=${BIN_DIR:-"$ROOT/build"}
status=0
for tool in cgrep cfd cdu; do
    BIN_DIR="$BIN" sh "$ROOT/tests/audit/${tool}_audit.sh" || status=1
done
BIN_DIR="$BIN" python3 "$ROOT/tests/audit/fuzz_cli.py" 80 || status=1
exit "$status"
