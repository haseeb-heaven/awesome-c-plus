#!/usr/bin/env bash
# Build cformat with the C+ compiler (macOS / Linux).
#
# Usage: build.sh [--release|--debug]
# Produces bin/cformat and, for release builds, dist/cformat-macos-arm64.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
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

mkdir -p bin
"$CPLUS" build src/cformat.cp "$MODE" --default --no-werror --sanitize=none -I src -o bin/cformat

if [ "$MODE" = "--release" ]; then
  mkdir -p dist
  cp bin/cformat dist/cformat-macos-arm64
  chmod +x dist/cformat-macos-arm64
fi
echo "bin/cformat"
