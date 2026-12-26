#!/usr/bin/env bash
# Build cwireshark with the C+ compiler (macOS / Linux).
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
    *) echo "unknown option: $arg" >&2; exit 2 ;;
  esac
done

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" build "$PROJECT_DIR/src/cwireshark.cp" "$MODE" --default --no-werror --sanitize=none -I "$PROJECT_DIR/src" -o "$PROJECT_DIR/bin/cwireshark"
echo "built bin/cwireshark"

if [ "$MODE" = "--release" ]; then
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/cwireshark" "$PROJECT_DIR/dist/cwireshark-macos-arm64"
  echo "copied dist/cwireshark-macos-arm64"
fi
echo "bin/cwireshark"
