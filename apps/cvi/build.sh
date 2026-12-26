#!/usr/bin/env bash
# Build cvi (Vim-inspired modal editor) with the C+ compiler.
# Usage: ./build.sh [--release|--debug]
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
    -h | --help)
      echo "usage: ./build.sh [--release|--debug]"
      exit 0
      ;;
    *)
      echo "error: unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

mkdir -p "$PROJECT_DIR/bin"

if [ "$MODE" = "--release" ]; then
  # Release builds disable the default UBSan instrumentation so the binary is
  # self-contained; runtime safety checks (bounds, null, ownership) stay on.
  "$CPLUS" build "$PROJECT_DIR/src/main.cp" --release --default --no-werror --sanitize=none -o "$PROJECT_DIR/bin/cvi"
else
  "$CPLUS" build "$PROJECT_DIR/src/main.cp" --debug --default --no-werror -o "$PROJECT_DIR/bin/cvi"
fi

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)
      mkdir -p "$PROJECT_DIR/dist"
      cp "$PROJECT_DIR/bin/cvi" "$PROJECT_DIR/dist/cvi-macos-arm64"
      ;;
    Linux-x86_64)
      mkdir -p "$PROJECT_DIR/dist"
      cp "$PROJECT_DIR/bin/cvi" "$PROJECT_DIR/dist/cvi-linux-x86_64"
      ;;
    Linux-aarch64)
      mkdir -p "$PROJECT_DIR/dist"
      cp "$PROJECT_DIR/bin/cvi" "$PROJECT_DIR/dist/cvi-linux-arm64"
      ;;
  esac
fi

echo "bin/cvi"
