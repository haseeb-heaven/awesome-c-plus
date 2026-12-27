#!/usr/bin/env bash
# Build cgit with the C+ compiler (c+ v0.4.0-alpha).
# Usage: ./build.sh [--release|--debug]
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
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
    --debug) MODE="--debug" ;;
    --release) MODE="--release" ;;
  esac
done

CURL_CFLAGS=()
CURL_LIBS=(-l curl)
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists libcurl 2>/dev/null; then
  read -r -a CURL_CFLAGS <<< "$(pkg-config --cflags libcurl)"
  read -r -a CURL_LIBS <<< "$(pkg-config --libs libcurl)"
fi

mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/dist"
"$CPLUS" "$PROJECT_DIR/src/cgit.cp" "$MODE" --sanitize=none --no-werror -I "$PROJECT_DIR/src" ${CURL_CFLAGS[@]+"${CURL_CFLAGS[@]}"} -l z -l curl -o "$PROJECT_DIR/bin/cgit" -- ${CURL_LIBS[@]+"${CURL_LIBS[@]}"}

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) cp "$PROJECT_DIR/bin/cgit" "$PROJECT_DIR/dist/cgit-macos-arm64" ;;
    Darwin-x86_64) cp "$PROJECT_DIR/bin/cgit" "$PROJECT_DIR/dist/cgit-macos-x86_64" ;;
    Linux-x86_64) cp "$PROJECT_DIR/bin/cgit" "$PROJECT_DIR/dist/cgit-linux-x86_64" ;;
    Linux-aarch64) cp "$PROJECT_DIR/bin/cgit" "$PROJECT_DIR/dist/cgit-linux-arm64" ;;
  esac
fi

echo "bin/cgit"
