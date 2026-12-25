#!/usr/bin/env bash
# Build tic-tac-toe natively.
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
mkdir -p "$DIR/bin"
"$CPLUS" build "$DIR/src/main.cp" --release --no-werror -o "$DIR/bin/tic-tac-toe"
echo "built $DIR/bin/tic-tac-toe"
