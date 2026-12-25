#!/bin/sh
# Build all six C+ CLI ports and run every port test suite.
# Exits non-zero if any suite fails.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CPLUS=${CPLUS_BIN:-"$ROOT/build/c+"}
BIN_DIR=${CLI_BIN_DIR:-"$ROOT/build"}
export CPLUS_BIN="$CPLUS"
export CLI_BIN_DIR="$BIN_DIR"
export CAWK_BIN="$BIN_DIR/cawk-rel"
export CJQ_BIN="$BIN_DIR/cjq-rel"
export CTOOLS_BIN="$BIN_DIR/ctools-rel"

sh "$ROOT/build.sh"

status=0
run() {
    name=$1
    shift
    echo "=== $name"
    if ! "$@"; then
        echo "=== $name FAILED" >&2
        status=1
    fi
}

run "cgrep/cfd/cdu e2e" sh "$ROOT/tests/run_cli_tests.sh"
run "cawk" python3 "$ROOT/tests/cawk_test.py"
run "cjq" python3 "$ROOT/tests/cjq_test.py"
run "ctools" python3 "$ROOT/tests/ctools_test.py"

exit "$status"
