#!/usr/bin/env bash
# Build cplus-browser-agent with the C+ compiler (macOS / Linux).
#
# Usage: build.sh [--release|--debug]
#   --release  optimised build (default), also copies dist/cplus-browser-agent-macos-arm64
#   --debug    unoptimised build for development
#
# Requires C+ 0.4.0-alpha. Resolution order: $CPLUS, ~/.capy/work/cplus-sdk-0.4.0,
# then `c+` on PATH.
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
    -h|--help)
      echo "usage: build.sh [--release|--debug]"
      exit 0
      ;;
    *)
      echo "error: unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

SRC="$PROJECT_DIR/src"
INC="$SRC/include"
BIN="$PROJECT_DIR/bin/cplus-browser-agent"
mkdir -p "$PROJECT_DIR/bin"

# Sources for Wave 0: entry point + base. Wave 1 adds module .cp files here.
SOURCES=(
  "$SRC/main.cp"
  "$SRC/base/cb_base.cp"
)

"$CPLUS" "${SOURCES[@]}" $MODE --default --no-werror --sanitize=none \
  -I "$INC" -I "$SRC" -l m -o "$BIN"
echo "built bin/cplus-browser-agent"

if [ "$MODE" = "--release" ]; then
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  [ "$OS" = "darwin" ] && OS="macos"
  ARCH="$(uname -m)"
  case "$ARCH" in
    arm64|aarch64) ARCH="arm64" ;;
    x86_64|amd64) ARCH="x86_64" ;;
  esac
  mkdir -p "$PROJECT_DIR/dist"
  cp "$BIN" "$PROJECT_DIR/dist/cplus-browser-agent-${OS}-${ARCH}"
  echo "copied dist/cplus-browser-agent-${OS}-${ARCH}"
fi
echo "bin/cplus-browser-agent"
