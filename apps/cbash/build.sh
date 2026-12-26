#!/usr/bin/env bash
# Build cbash with the C+ compiler (macOS / Linux), Modern C+ default safe mode.
set -euo pipefail
cd "$(dirname "$0")"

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
"$CPLUS" build src/cbash.cp "$MODE" --default --no-werror --sanitize=none -I src -o bin/cbash
echo "built bin/cbash"

if [ "$MODE" = "--release" ]; then
  mkdir -p dist
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  ARCH="$(uname -m)"
  case "$OS" in
    darwin) OS="macos" ;;
    linux) OS="linux" ;;
  esac
  cp bin/cbash "dist/cbash-${OS}-${ARCH}"
  echo "copied dist/cbash-${OS}-${ARCH}"
fi
echo "bin/cbash"
