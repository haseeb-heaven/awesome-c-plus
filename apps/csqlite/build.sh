#!/usr/bin/env bash
# Build csqlite (CLI + embeddable library object) with the C+ compiler.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found (install c+ 0.4.0-alpha or set CPLUS=/path/to/c+)" >&2
    exit 1
  fi
fi

MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done

mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/dist"
"$CPLUS" build "$PROJECT_DIR/src/csqlite.cp" "$MODE" --default --no-werror --sanitize=none -o "$PROJECT_DIR/bin/csqlite"
"$CPLUS" -c "$PROJECT_DIR/src/csqlite_lib.cp" "$MODE" --default --no-werror --sanitize=none -o "$PROJECT_DIR/bin/csqlite.o"

if [ "$MODE" = "--release" ] && [ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ]; then
  cp "$PROJECT_DIR/bin/csqlite" "$PROJECT_DIR/dist/csqlite-macos-arm64"
fi
echo "bin/csqlite"
