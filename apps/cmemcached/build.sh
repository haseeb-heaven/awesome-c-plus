#!/usr/bin/env bash
# Build cmemcached with the C+ compiler (macOS / Linux).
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

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" "$PROJECT_DIR/src/cmemcached.cp" "$MODE" --default --no-werror --sanitize=none -o "$PROJECT_DIR/bin/cmemcached"
echo "built bin/cmemcached"

if [ "$MODE" = "--release" ]; then
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/cmemcached" "$PROJECT_DIR/dist/cmemcached-macos-arm64"
  echo "copied dist/cmemcached-macos-arm64"
fi

echo "bin/cmemcached"
