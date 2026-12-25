#!/usr/bin/env bash
# Build the CLI tic-tac-toe game with the C+ compiler.
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi
SDK="${CPLUS_SDK_DIR:-$(cd "$(dirname "$CPLUS")/.." && pwd)}"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done
CC="${CC:-clang}"
FRAMEWORKS=""
if [ "$(uname -s)" = "Darwin" ]; then
  FRAMEWORKS="-framework CoreAudio -framework AudioToolbox -framework CoreFoundation"
fi
have_pkg() { command -v pkg-config >/dev/null 2>&1 && pkg-config --exists "$1"; }
mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" "$PROJECT_DIR/src/tic_tac_toe_cli.cp" "$MODE" --default --no-werror --sanitize=none \
  -o "$PROJECT_DIR/bin/tic-tac-toe"
echo "bin/tic-tac-toe"
